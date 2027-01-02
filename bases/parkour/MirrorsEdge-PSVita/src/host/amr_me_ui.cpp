// Host inspection of the interface scenes of the player's own packages.
//   amr_me_ui <dir> reach <Package.Scene>...
// lists the classes of the objects of these scenes, every script function that
// can run in them, and every native function that these scripts can call.
//   amr_me_ui <dir> places <width> <height> <Package.Scene>...
// resolves the position of every widget. At 1280 720 it compares them with the
// ones that the editor of the PC game left in the packages.
//   amr_me_ui <dir> open <width> <height> <Package.Scene>...
// opens the scenes one above the other, runs their scripts, and lists the states,
// the focus, the native functions that are missing and the script errors.
//   amr_me_ui <dir> drive <Package.Scene> <seed> <orders>
// writes random orders to the widgets and what they did, for tools/ui_tree_bench.
//   amr_me_ui <dir> widgets <seed> <count>
//   amr_me_ui <dir> tabs <seed> <count>
// call the functions of random widgets, or of random tab controls, and list what they ask, for tools/ui_tree_bench/widgets.py and tabs.py.
//   amr_me_ui <dir> chapter <SP01a|SP01b|SP02> <new folder for a save>
// goes from a save of that chapter to the name above the pause, with <dir>/maps/<its map>.upk, and compares it with the text
// of the player's own language.
// With ME_PICTURE=<file.ppm> it draws them too, and lists every quad. ME_GAME is then the folder of the PC game,
// ME_BATCHES draws the picture from the list of draws of the console and gives the difference,
// ME_LAYER lists what happens to the whole layer at each update,
// ME_TIME the clock of the renderer in seconds, ME_FRAMES the number of updates before the keys, and again before the drawing.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/instance.h"
#include "core/me_campaign.h"
#include "core/linker.h"
#include "core/me_save.h"
#include "core/me_world.h"
#include "core/natives_engine.h"
#include "core/script.h"
#include "core/ui/base.h"
#include "core/ui/widget_objects.h"
#include "core/ui/data.h"
#include "core/vm.h"
#include "core/world.h"
#include "host/film_line_bench.h"
#include "host/ui_action_bench.h"
#include "host/ui_widget_bench.h"
#include "host/ui_picture.h"

using namespace amr;

namespace {

const char* const kCode[] = {"Core", "Engine", "GameFramework", "IpDrv", "Ts", "Tp", "Fp", "TdGame"};
const char* const kInterface[] = {"EngineFonts", "DefaultUISkin", "UI_Fonts_Final", "UI_Skins", "TdUIResources", "TdUI",
                                  "TdUI_FrontEnd",
                                  "TdUI_InGame", "TdUI_InGame_Tutorial", "TdUI_Options",
                                  "TdUI_FrontEnd_TimeTrial", "TdUIResources_CheckpointImages", "TdMenuContent"};
const char* const kIfThere[] = {"TdUI_FrontEnd_LevelRace", "TdUI_InGame_LevelRace", "TdUI_InGame_TimeTrial", "TdUIResources_InGame_TimeTrial"};

bool under(const Object* object, const Object* top) {
    for (; object; object = object->outer)
        if (object == top) return true;
    return false;
}

Function* find_function(const Class* type, Name name) {
    for (; type; type = type->super_class())
        for (auto* field = type->children; field; field = field->next)
            if (field->kind == ObjKind::Function && field->name == name) return static_cast<Function*>(field);
    return nullptr;
}

int reach(Linker& linker, const ConfigDb& config, const std::vector<std::string>& scenes) {
    std::map<std::string, size_t> count;
    std::set<Class*> classes;
    for (const auto& path : scenes) {
        const Object* scene = linker.find(path);
        if (!scene) {
            std::fprintf(stderr, "no scene %s\n", path.c_str());
            return 1;
        }
        for (const Object* object : linker.objects())
            if (object && object->cls && under(object, scene)) {
                ++count[object->cls->path()];
                classes.insert(object->cls);
            }
    }
    // The stores and their rows: the scripts ask them by name.
    if (const auto* top = linker.find_class("Engine.UIDataProvider"))
        for (Object* object : linker.objects())
            if (object && object->kind == ObjKind::Class)
                for (auto* c = static_cast<Class*>(object); c; c = c->super_class())
                    if (c == top) classes.insert(static_cast<Class*>(object));
    // What is always there, whatever the scene.
    for (const char* path : {"TdGame.TdGameUISceneClient", "TdGame.TdUIInteraction", "Engine.DataStoreClient"})
        if (auto* type = linker.find_class(path)) classes.insert(type);
    for (const auto& row : count) std::printf("class\t%s\t%zu\n", row.first.c_str(), row.second);

    std::vector<Function*> open;
    std::map<Function*, std::string> seen;  // with the first caller
    auto add = [&](Function* function, const std::string& from) {
        if (function && seen.emplace(function, from).second) open.push_back(function);
    };
    for (auto* type : classes)
        for (auto* base = type; base; base = base->super_class())
            for (auto* field = base->children; field; field = field->next)
                if (field->kind == ObjKind::Function) {
                    auto* function = static_cast<Function*>(field);
                    if (function->func_flags & FUNC_Event) add(function, "engine");
                }
    std::set<std::string> elsewhere;
    while (!open.empty()) {
        auto* function = open.back();
        open.pop_back();
        const std::string from = function->path();
        // A call by name can end in any class of the scenes.
        auto by_name = [&](Name name) {
            bool found = false;
            for (auto* type : classes)
                if (auto* target = find_function(type, name)) {
                    add(target, from);
                    found = true;
                }
            if (!found) elsewhere.insert(names().text(name.index));
        };
        ScriptVisitor visitor;
        visitor.on_virtual_call = [&](int32_t, Name name) { by_name(name); };
        visitor.on_function_ref = [&](int32_t, uint32_t id) {
            auto* target = linker.object(id);
            if (target && target->kind == ObjKind::Function) add(static_cast<Function*>(target), from);
        };
        // Delegates are set by the name of the function.
        visitor.on_name_ref = [&](int32_t, Name name) {
            for (auto* type : classes)
                if (auto* target = find_function(type, name)) add(target, from);
        };
        std::string error;
        if (!function->script.empty() && !walk_script(*function, visitor, &error)) {
            std::fprintf(stderr, "%s: %s\n", from.c_str(), error.c_str());
            return 1;
        }
    }
    std::map<std::string, std::string> natives, scripts;
    for (const auto& item : seen)
        (item.first->func_flags & FUNC_Native ? natives : scripts)[item.first->path()] = item.second;
    // Which of them have code of ours, with everything of the menus and of the game in place.
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    register_engine_actor_natives(vm, world);
    register_me_player_natives(vm);
    register_me_pc_startup_natives(vm);
    world.set_game_config(config);
    MeNativeState state;
    vm.me_state = &state;
    ui::Runtime runtime(world, vm);
    MeProfile profile = default_me_profile();
    ui::set_save(runtime, &profile, ".");
    std::string error;
    if (!runtime.start(&error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    for (const auto& row : natives) {
        const auto* own = static_cast<const Function*>(linker.find(row.first, "Function"));
        std::printf("native\t%s\t%s\t%s\n", row.first.c_str(), row.second.c_str(), vm.native_of(own) ? "written" : "NOT WRITTEN");
    }
    for (const auto& row : scripts) std::printf("script\t%s\t%s\n", row.first.c_str(), row.second.c_str());
    for (const auto& name : elsewhere) std::printf("elsewhere\t%s\n", name.c_str());
    return 0;
}

// The copy has the children of its source in the same order.
void compare(ui::Runtime& r, Object* source, Object* copy, bool reference, int& widgets, int& faces, int& wrong) {
    for (int32_t i = 0; i < ui::children_of(r, copy).num; ++i) {
        auto* child = ui::child_of(r, copy, i);
        auto* from = ui::child_of(r, source, i);
        if (!child || !from) continue;
        const float* now = r.edges(child);
        // RenderBounds is not saved, but a docked face leaves its pixels in Position.
        const auto& saved = ui::position_of(r, from);
        const float* then = saved.value;
        bool same = true;
        for (int face = 0; face < ui::FaceCount; ++face)
            if (saved.scale[face] == ui::Scale::PixelViewport) {
                ++faces;
                same &= std::fabs(now[face] - then[face]) <= 0.01f;
            }
        ++widgets;
        if (reference && !same) ++wrong;
        if (!reference || !same)
            std::printf("%s\t%s\t%s\t%g %g %g %g\t%g %g %g %g\n", same || !reference ? "" : "DIFFERENT",
                        apt::type_name(child).c_str(), child->path().c_str(), now[0], now[1], now[2], now[3],
                        then[0], then[1], then[2], then[3]);
        compare(r, from, child, reference, widgets, faces, wrong);
    }
}

int places(Linker& linker, float width, float height, const std::vector<std::string>& scenes) {
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    ui::Runtime runtime(world, vm);
    std::string error;
    if (!runtime.bind_layout(&error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    ui::add_positions(runtime);
    ui::add_tabs(runtime);
    runtime.client = vm.new_object(linker.find_class("TdGame.TdGameUISceneClient"), nullptr, names().make("Client"));
    const bool reference = width == 1280.f && height == 720.f;
    int widgets = 0, faces = 0, wrong = 0;
    for (const auto& path : scenes) {
        auto* source = linker.find(path);
        if (!source) {
            std::fprintf(stderr, "no scene %s\n", path.c_str());
            return 1;
        }
        // The ties of a page of tabs are the work of its control: without the saved ones it must make them again.
        std::vector<std::pair<uint8_t*, std::array<float, 4>>> saved;  // what the result is compared with
        const auto untie = [&](Object* o) {
            const auto docks = apt::property(o, "DockTargets");
            Object* none[4] = {};
            const uint8_t nowhere[4] = {4, 4, 4, 4};
            std::memcpy(const_cast<uint8_t*>(docks.field("TargetWidget").data), none, sizeof none);
            std::memcpy(const_cast<uint8_t*>(docks.field("TargetFace").data), nowhere, sizeof nowhere);
            const float lost[4] = {3.f, 5.f, 7.f, 11.f};
            auto* at = const_cast<uint8_t*>(apt::property(o, "Position").field("Value").data);
            saved.push_back({at, {}});
            std::memcpy(saved.back().second.data(), at, sizeof lost);
            std::memcpy(at, lost, sizeof lost);
        };
        int tabs = 0;
        std::function<void(Object*)> loosen = [&](Object* o) {
            if (apt::is_a(o, "UITabControl")) {
                world.set_bool(o, "bUpdateLayout", true);
                const auto pages = apt::property(o, "Pages");
                for (int32_t i = 0; i < pages.array().num; ++i, ++tabs) {
                    auto* page = pages.element(i).object();
                    untie(page);
                    untie(apt::property(page, "TabButton").object());
                }
            }
            for (int32_t i = 0; i < ui::children_of(runtime, o).num; ++i)
                if (auto* child = ui::child_of(runtime, o, i)) loosen(child);
        };
        loosen(source);
        if (tabs) std::printf("tabs\t%d\n", tabs);
        auto* scene = runtime.place(source, width, height);
        for (const auto& was : saved) std::memcpy(was.first, was.second.data(), sizeof was.second);
        const int before = widgets, bad = wrong;
        compare(runtime, source, scene, reference, widgets, faces, wrong);
        std::printf("scene\t%s\t%d widgets\t%d different\n", path.c_str(), widgets - before, wrong - bad);
    }
    std::printf("all\t%d widgets\t%d faces\t%d different\n", widgets, faces, wrong);
    return wrong ? 1 : 0;
}

void describe(ui::Runtime& r, Object* o, int depth) {
    for (int32_t i = 0; i < ui::children_of(r, o).num; ++i) {
        auto* child = ui::child_of(r, o, i);
        if (!child) continue;
        std::string states;
        const auto stack = apt::property(child, "StateStack");
        for (int32_t k = 0; k < stack.array().num; ++k) states += " " + apt::type_name(stack.element(k).object()).substr(8);
        const float* edge = r.edges(child);
        std::printf("%*s%s\t%s\t%s%s\t%g %g %g %g\n", depth * 2, "", names().str(child->name).c_str(),
                    apt::type_name(child).c_str(), r.world.get_bool(child, "bHidden") ? "hidden" : "", states.c_str(),
                    edge[0], edge[1], edge[2], edge[3]);
        describe(r, child, depth + 1);
    }
}

// With keys, they are pressed and let go one after the other, and the focus is told each time.
// Four stretches for the bar of a time trial: no race runs here to give them.
void race_example(ui::Runtime& r) {
    const std::vector<float> lengths = {120.f, 85.5f, 240.f, 60.f}, times = {1.25f, -.5f, 2.f, -3.75f}, parts = {.25f, .2f, .4f, .15f};
    const auto fill = [](Object* o, const char* name, const std::vector<float>& values) {
        auto& list = *reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(apt::property(o, name).data));
        array_resize(list, int32_t(values.size()), sizeof(float));
        std::copy(values.begin(), values.end(), static_cast<float*>(list.data));
    };
    const std::function<void(Object*)> visit = [&](Object* o) {
        if (apt::is_a(o, "TdUIRaceProgressBar")) {
            fill(o, "SectionData", r.world.get_byte(o, "BarType") ? lengths : times);
            fill(o, "SectionPctLength", parts);
        }
        const auto kids = apt::property(o, "Children").array();
        for (int32_t i = 0; i < kids.num; ++i)
            if (auto* child = static_cast<Object**>(kids.data)[i]) visit(child);
    };
    const auto scenes = apt::property(r.client, "ActiveScenes").array();
    for (int32_t i = 0; i < scenes.num; ++i) visit(static_cast<Object**>(scenes.data)[i]);
    ui::DrawList first;
    r.draw(first);  // makes the texts
}

int open(Linker& linker, const ConfigDb& config, float width, float height, const std::vector<std::string>& scenes,
         const std::vector<std::string>& keys = {}) {
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    register_engine_actor_natives(vm, world);
    register_me_player_natives(vm);
    register_me_pc_startup_natives(vm);
    world.set_game_config(config);
    MeNativeState state;  // the materials that the scripts make keep their parameters
    vm.me_state = &state;
    ui::Runtime runtime(world, vm);
    auto made = [&](const char* path) { return vm.new_object(linker.find_class(path), nullptr, names().make(path)); };
    auto* player = made("Engine.LocalPlayer");
    auto* controller = made("TdGame.TdPlayerController");
    world.set_object(player, "Actor", controller);
    world.set_object(controller, "Player", player);
    runtime.impl().player = player;
    runtime.resize(width, height);
    MeProfile profile = default_me_profile();
    ui::set_save(runtime, &profile, ".");
    std::string error;
    if (!runtime.start(&error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    runtime.command = [](const std::string& text) { std::printf("command\t%s\n", text.c_str()); };
    for (const auto& path : scenes) {
        auto* source = linker.find(path);
        Object* scene = nullptr;
        if (!source || !runtime.open(source, 0, &scene) || !scene) {
            std::fprintf(stderr, "%s did not open\n", path.c_str());
            continue;
        }
        runtime.tick(1.f / 30.f);
        std::printf("scene\t%s\n", path.c_str());
        describe(runtime, scene, 1);
        if (auto* focus = runtime.focused(scene)) std::printf("focus\t%s\n", names().str(focus->name).c_str());
    }
    const auto wait = [&] {
        const char* frames = std::getenv("ME_FRAMES");
        for (int i = frames ? std::atoi(frames) : 0; i > 0; --i) {
            runtime.tick(1.f / 30.f);
            if (std::getenv("ME_LAYER")) std::printf("layer\t%d\t%zu texts\n", ui::background_pale(runtime), ui::drawn(runtime).strings.size());
        }
    };
    wait();
    for (const auto& key : keys) {
        for (const auto kind : {ui::KeyEvent::Pressed, ui::KeyEvent::Released}) {
            const bool used = runtime.key(names().make(key), kind, 1.f, 1.f / 30.f);
            runtime.tick(1.f / 30.f);
            const auto list = apt::property(runtime.client, "ActiveScenes").array();
            auto* top = list.num ? static_cast<Object**>(list.data)[list.num - 1] : nullptr;
            auto* focus = top ? runtime.focused(top) : nullptr;
            std::printf("key\t%s\t%s\t%s\t%s\t%s\n", key.c_str(), kind == ui::KeyEvent::Pressed ? "down" : "up",
                        used ? "used" : "-", top ? names().str(world.get_name(top, "SceneTag")).c_str() : "no scene",
                        focus ? names().str(focus->name).c_str() : "-");
        }
        wait();
    }
    if (std::getenv("ME_RACE")) race_example(runtime);
    if (const char* file = std::getenv("ME_TEXTS")) write_ui_texts(runtime, file);
    // There is no world here, so its time is zero: the credits started that long ago.
    if (const char* time = std::getenv("ME_TIME"))
        if (const auto list = apt::property(runtime.client, "ActiveScenes").array(); list.num)
            if (auto* scene = *static_cast<Object**>(list.data); apt::is_a(scene, "TdUIScene_TdCredits"))
                world.set_float(scene, "StartTime", -float(std::atof(time)));
    if (const char* file = std::getenv("ME_PICTURE")) {
        ui::DrawList list;
        runtime.draw(list);
        for (const auto& q : list.quads)
            std::printf("quad\t%s\t%g %g %g %g\t%g %g %g %g\t%g %g %g %g\n", q.texture ? q.texture->path().c_str() : "",
                        q.x[0], q.y[0], q.x[2], q.y[2], q.u0, q.v0, q.u1, q.v1, q.color[0], q.color[1], q.color[2], q.color[3]);
        const char* game = std::getenv("ME_GAME");
        std::fprintf(stderr, "layer\tpale %d\n", ui::background_pale(runtime));
        if (!write_ui_picture(list, 1.f, int(width), int(height), game ? game : "", file)) std::fprintf(stderr, "no picture\n");
    }
    for (const auto& line : vm.log()) std::fprintf(stderr, "log\t%s\n", line.c_str());
    for (const auto& name : vm.missing_natives()) std::printf("missing\t%s\n", name.c_str());
    for (const auto& name : runtime.impl().unwritten) std::printf("unwritten\t%s\n", name.c_str());
    for (const auto& item : world.event_errors()) std::printf("error\t%s\t%d\n", item.first.c_str(), int(item.second));
    return vm.missing_natives().empty() && world.event_errors().empty() ? 0 : 1;
}

// The scripts of the pause ask the world for the name of its map, the list of chapters for the name of that map, and keep what is
// after the dash.
int chapter_name(Linker& linker, const ConfigDb& config, const std::string& id, const std::string& map) {
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    register_engine_actor_natives(vm, world);
    register_me_player_natives(vm);
    register_me_pc_startup_natives(vm);
    world.set_game_config(config);
    MeNativeState state;
    vm.me_state = &state;
    std::string error;
    if (!world.adopt_levels({map}, &error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    ui::Runtime runtime(world, vm);
    auto* player = vm.new_object(linker.find_class("Engine.LocalPlayer"), nullptr, names().make("Player"));
    auto* controller = vm.new_object(linker.find_class("TdGame.TdPlayerController"), nullptr, names().make("Controller"));
    world.set_object(player, "Actor", controller);
    world.set_object(controller, "Player", player);
    runtime.impl().player = player;
    runtime.resize(960.f, 544.f);
    MeProfile profile = default_me_profile();
    ui::set_save(runtime, &profile, ".");
    Object* scene = nullptr;
    auto* source = linker.find("TdUI_InGame.TdSPPause");
    if (!runtime.start(&error) || !source || !runtime.open(source, 0, &scene) || !scene)
        return std::fprintf(stderr, "the pause did not open %s\n", error.c_str()), 1;
    runtime.tick(1.f / 30.f);
    ui::DrawList list;
    runtime.draw(list);
    std::string shown;
    for (const auto& [component, text] : ui::drawn(runtime).strings)
        if (component->outer && names().str(component->outer->name) == "TitleLabel") shown = ui::free_text(text);
    std::string wanted = localize(config, id + " UIDataProvider_TdMaps", "MapName", "TdGame");
    if (const auto dash = wanted.find('-'); dash != std::string::npos) wanted.erase(0, wanted.find_first_not_of(' ', dash + 1));
    const bool same = !wanted.empty() && shown == wanted;
    std::printf("%s\t%s\t%s\t%s\t%s\n", same ? "same" : "DIFFERENT", id.c_str(), map.c_str(), shown.c_str(), wanted.c_str());
    return same ? 0 : 1;
}

// The tree of a scene and a list of random orders to its widgets, with the state of every widget after each order.
// tools/ui_tree_bench gives the same tree and the same orders to the functions of the PC program.
struct Drive {
    ui::Runtime& r;
    std::vector<Object*> list;  // the scene, then its widgets, each before its children
    std::map<const Object*, int> number;
    uint32_t answers = 0;

    void collect(Object* o) {
        number[o] = int(list.size());
        list.push_back(o);
        for (int32_t i = 0; i < ui::children_of(r, o).num; ++i)
            if (auto* child = ui::child_of(r, o, i)) collect(child);
    }
    int id(const Object* o) const {
        const auto it = number.find(o);
        return it == number.end() ? -1 : it->second;
    }
    std::vector<Object*> objects(Object* o, const char* name) const {
        const auto a = apt::property(o, name).array();
        return {static_cast<Object**>(a.data), static_cast<Object**>(a.data) + a.num};
    }
    int32_t number_of(Object* o, const char* name) const { return apt::property(o, name).as<int32_t>(PropKind::Int); }
    static std::string name(const Object* o) { return names().str(o->cls->name); }
    std::string who(const Object* o) const {  // a widget, or a state of one
        if (const int at = id(o); at >= 0) return std::to_string(at);
        const int owner = o ? id(o->outer) : -1;
        return owner < 0 ? "?" : std::to_string(owner) + "." + name(o);
    }
    void tree() {
        std::set<const Class*> kinds;
        for (auto* o : list)
            for (auto* state : objects(o, "InactiveStates")) kinds.insert(state->cls);
        for (auto* o : list)
            for (auto* type : objects(o, "DefaultStates"))
                if (type) kinds.insert(static_cast<const Class*>(type));
        for (auto* o : list)
            if (apt::is_a(o, "UITabButton")) kinds.insert(r.vm.linker().find_class("Engine.UIState_TargetedTab"));
        for (const auto* type : kinds)
            std::printf("state\t%s\t%s\t%d\n", names().str(type->name).c_str(), names().str(type->super_class()->name).c_str(),
                        r.world.get_byte(type->cdo, "StackPriority"));
        for (auto* o : list) {
            const bool widget = ui::is_widget(r, o);
            std::string chain;
            for (const auto* type = static_cast<const Class*>(o->cls); type; type = type->super_class())
                chain += (chain.empty() ? "" : "<") + names().str(type->name);
            std::printf("node\t%d\t%s\t%d\t%d\t%d\t%d\t%u\t%d\t%.9g", id(o), chain.c_str(), id(ui::parent_of(r, o)),
                        r.world.get_bool(o, "bHidden"), r.world.get_bool(o, "bNeverFocus"),
                        r.world.get_byte(o, "PlayerInputMask"), widget ? uint32_t(number_of(o, "PrivateFlags")) : 0u,
                        widget ? number_of(o, "TabIndex") : 0, r.world.get_float(o, "ZDepth"));
            for (int face = 0; face < ui::FaceCount; ++face)
                std::printf("\t%.9g", widget ? r.edges(o)[face] : face < 2 ? 0.f : r.viewport()[face - 2]);
            for (auto* state : objects(o, "InactiveStates")) std::printf("\t%s", name(state).c_str());
            std::printf("\n");
            const auto* first = apt::property(o, "InitialState").object();
            std::printf("default\t%d\t%s", id(o), first ? names().str(first->name).c_str() : "-");
            for (auto* type : objects(o, "DefaultStates")) std::printf("\t%s", type ? names().str(type->name).c_str() : "-");
            std::printf("\n");
            if (widget) {
                const auto links = apt::property(o, "NavigationTargets");
                Object* forced[4] = {};
                std::memcpy(forced, links.field("ForcedNavigationTarget").data, sizeof forced);
                const auto* refused = links.field("bNullOverride").data;
                std::printf("forced\t%d", id(o));
                for (int face = 0; face < 4; ++face) std::printf("\t%d\t%d", id(forced[face]), refused[face]);
                std::printf("\n");
            }
            if (auto* provider = apt::property(o, "EventProvider").object()) {
                const auto off = apt::property(provider, "DisabledEventAliases");
                if (off.array().num) std::printf("off\t%d", id(o));
                for (int32_t i = 0; i < off.array().num; ++i)
                    std::printf("\t%s%s", names().str(off.element(i).as<Name>(PropKind::Name)).c_str(), i + 1 == off.array().num ? "\n" : "");
            }
            if (apt::is_a(o, "UITabControl")) {
                std::printf("tabs\t%d\t%d\t%d", id(o), r.world.get_bool(o, "bAllowPagePreviews"), id(apt::property(o, "ActivePage").object()));
                for (auto* page : objects(o, "Pages")) std::printf("\t%d\t%d", id(page), id(apt::property(page, "TabButton").object()));
                std::printf("\n");
            }
            std::printf("cues\t%d", id(o));
            for (const char* cue : {"FocusedCue", "NavigateUpCue", "NavigateDownCue", "NavigateLeftCue", "NavigateRightCue", "ClickedCue",
                                    "MouseEnterCue"})
                if (const auto field = apt::property(o, cue); field.data && !field.as<Name>(PropKind::Name).none())
                    std::printf("\t%s\t%s", cue, names().str(field.as<Name>(PropKind::Name)).c_str());
            std::printf("\n");
            for (const auto* p : o->cls->all_props) {
                if (p->pk != PropKind::Delegate) continue;
                const auto bound = apt::Value{p, o->props + p->offset}.as<ScriptDelegate>(PropKind::Delegate);
                if (!bound.function.none())
                    std::printf("bound\t%d\t%s\t%d\t%s\n", id(o), names().str(p->name).c_str(),
                                id(bound.object ? bound.object : o), names().str(bound.function).c_str());
            }
            for (auto* state : objects(o, "InactiveStates"))
                if (const auto n = apt::property(state, "StateInputActions").array().num)
                    std::printf("actions\t%d\t%s\t%d\n", id(o), name(state).c_str(), n);
        }
    }
    void show() {
        for (auto* o : list) {
            std::printf("is\t%d", id(o));
            for (auto* state : objects(o, "StateStack"))
                std::printf("\t%s:%d:%d", name(state).c_str(), r.world.get_byte(state, "StackPriority"),
                            r.world.get_byte(state, "PlayerIndexMask"));
            Object* focus[2] = {};
            std::memcpy(focus, apt::property(o, "FocusControls").array().data, sizeof focus);
            std::printf("\tfocus:%d:%d\n", id(focus[0]), id(focus[1]));
        }
    }
    // Which edge of which widget each edge follows, how far from it, and in what unit.
    void ties(const std::vector<Object*>& widgets, const char* tag) {
        for (auto* o : widgets) {
            const auto& dock = ui::dock_of(r, o);
            std::printf("%s\t%d", tag, id(o));
            for (int face = 0; face < 4; ++face) {
                const auto* to = dock.target[face];
                std::printf("\t%d %d %.9g %d", to == o ? 0 : id(to), dock.target_face[face], dock.padding[face], int(dock.padding_scale[face]));
            }
            std::printf("\n");
        }
    }
    // The player's table of what a key means, as it stands in the configuration.
    std::vector<Name> aliases(Linker& linker) {
        std::vector<Name> keys;
        const auto rows = apt::property(linker.find_class("Engine.UIInputConfiguration")->cdo, "WidgetInputAliases");
        const auto text = [](const apt::Value& v) { return str_get(*reinterpret_cast<const ScriptArray*>(v.data)); };
        for (int32_t i = 0; i < rows.array().num; ++i)
            for (int32_t k = 0; k < rows.element(i).field("WidgetStates").array().num; ++k) {
                const auto state = rows.element(i).field("WidgetStates").element(k);
                for (int32_t a = 0; a < state.field("StateInputAliases").array().num; ++a) {
                    const auto alias = state.field("StateInputAliases").element(a);
                    std::printf("alias\t%d\t%s\t%d\t%s\t%s", i, text(rows.element(i).field("WidgetClassName")).c_str(), k,
                                text(state.field("StateClassName")).c_str(),
                                names().str(alias.field("InputAliasName").as<Name>(PropKind::Name)).c_str());
                    for (int32_t n = 0; n < alias.field("LinkedInputKeys").array().num; ++n) {
                        const auto key = alias.field("LinkedInputKeys").element(n);
                        const auto named = key.field("InputKeyName").as<Name>(PropKind::Name);
                        std::printf("\t%s:%d", names().str(named).c_str(), key.field("ModifierKeyFlags").as<uint8_t>(PropKind::Byte));
                        if (std::find(keys.begin(), keys.end(), named) == keys.end()) keys.push_back(named);
                    }
                    std::printf("\n");
                }
            }
        return keys;
    }
    void listeners(const std::vector<Name>& keys) {
        for (const auto key : keys) {
            const auto who = ui::key_listeners(r, list[0], key, 0);
            if (who.empty()) continue;
            std::printf("heard\t%s", names().str(key).c_str());
            for (auto* o : who) std::printf("\t%d", id(o));
            std::printf("\n");
        }
    }
    void links() {
        for (auto* o : list) {
            Object* chain[4] = {};
            std::memcpy(chain, apt::property(o, "FocusPropagation").array().data, sizeof chain);
            Object* near[4] = {};
            if (ui::is_widget(r, o)) std::memcpy(near, apt::property(o, "NavigationTargets").data, sizeof near);
            std::printf("links\t%d\t%d\t%d %d %d %d\t%d %d %d %d\n", id(o), ui::is_widget(r, o) ? number_of(o, "TabIndex") : 0,
                        id(chain[0]), id(chain[1]), id(chain[2]), id(chain[3]), id(near[0]), id(near[1]), id(near[2]), id(near[3]));
        }
    }
};

int drive(Linker& linker, const std::string& path, uint32_t seed, int count) {
    const uint32_t seed_given = seed;
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    ui::Runtime runtime(world, vm);
    std::string error;
    auto* source = linker.find(path);
    if (!source || !runtime.bind_layout(&error)) return std::fprintf(stderr, "%s %s\n", path.c_str(), error.c_str()), 1;
    ui::add_base(runtime);
    ui::add_tabs(runtime);
    runtime.client = vm.new_object(linker.find_class("TdGame.TdGameUISceneClient"), nullptr, names().make("Client"));
    runtime.impl().player = vm.new_object(linker.find_class("Engine.LocalPlayer"), nullptr, names().make("Player"));
    runtime.interaction = vm.new_object(linker.find_class("TdGame.TdUIInteraction"), nullptr, names().make("Interaction"));
    Drive d{runtime, {}, {}};
    bool telling = false;
    runtime.impl().probe = [&](Object* o, const std::string& what, bool* result) {
        // One answer in eleven is no: the way back must be the same too.
        if (result) *result = ++d.answers * 2654435761u % 11 != 0;
        std::string given;
        if (what.compare(0, 8, "Activate") == 0 && what.size() > 8 && what.compare(what.size() - 4, 4, "Page") == 0)
            for (const auto& arg : *runtime.impl().given)
                given += " " + std::to_string(arg.kind == ui::Arg::Reference ? d.id(arg.object) : int(arg.number));
        if (telling) std::printf("call\t%s\t%s%s\n", d.who(o).c_str(), what.c_str(), given.c_str());
        return true;
    };
    auto* scene = runtime.place(source, 1280.f, 720.f);
    // The bars beside a list work on their own parts: they have a bench of their own.
    std::function<void(Object*)> unbar = [&](Object* o) {
        auto& children = ui::children_of(runtime, o);
        auto** at = static_cast<Object**>(children.data);
        children.num = int32_t(std::remove_if(at, at + children.num, [](Object* c) { return apt::is_a(c, "UIScrollbar"); }) - at);
        for (int32_t i = 0; i < children.num; ++i)
            if (at[i]) unbar(at[i]);
    };
    unbar(scene);
    d.collect(scene);
    std::vector<Object*> tabs;  // the controls, then their pages and buttons
    for (auto* o : d.list)
        if (apt::is_a(o, "UITabControl")) {
            tabs.push_back(o);
            const auto pages = d.objects(o, "Pages");
            for (auto* page : pages) tabs.push_back(page), tabs.push_back(apt::property(page, "TabButton").object());
            world.set_bool(o, "bAllowPagePreviews", seed % 3 != 0);  // the game has it off everywhere
            const size_t shown = seed / 3 % (pages.size() + 1);
            world.set_object(o, "ActivePage", shown < pages.size() ? pages[shown] : nullptr);
        }
    // The scenes of the game are saved with all their states: with an even seed some widgets lose them first.
    for (auto* o : d.list)
        if (seed % 2 == 0 && d.id(o) % 3 != 0)
            array_resize(*reinterpret_cast<ScriptArray*>(o->props + apt::find_property(o->cls, "InactiveStates")->offset),
                         d.id(o) % 3 - 1, sizeof(Object*));
    // The scripts bind these when a page opens. Here chance does, for the functions that no script needs too.
    const char* const calls[] = {"OnRawInputKey", "OnProcessInputKey", "OnPressed", "OnPressRepeat", "OnPressRelease",
                                 "OnClicked", "OnDoubleClick", "OnClickNotification", "IsActivationAllowed"};
    for (auto* o : d.list)
        for (const char* call : calls) {
            const auto field = apt::property(o, (std::string("__") + call + "__Delegate").c_str());
            seed = seed * 1664525u + 1013904223u;
            if (!field.data || (seed >> 12) % 6) continue;
            ScriptDelegate bound{};
            bound.function = names().make(std::string("Test") + call);
            std::memcpy(const_cast<uint8_t*>(field.data), &bound, sizeof bound);
        }
    const auto keys = d.aliases(linker);
    std::vector<Name> sticks;
    const auto axes = apt::property(linker.find_class("Engine.UIInputConfiguration")->cdo, "AxisEmulationDefinitions");
    for (int32_t i = 0; i < axes.array().num; ++i) {
        const auto row = axes.element(i);
        const auto name = [&](const char* field, int at) {
            Name key;
            std::memcpy(&key, row.field(field).data + at * int(sizeof key), sizeof key);
            return names().str(key);
        };
        sticks.push_back(row.field("AxisInputKey").as<Name>(PropKind::Name));
        std::printf("axis\t%s\t%s\t%d\t%s\t%s\n", name("AxisInputKey", 0).c_str(), name("AdjacentAxisInputKey", 0).c_str(),
                    row.field("bEmulateButtonPress").flag(), name("InputKeyToEmulate", 0).c_str(), name("InputKeyToEmulate", 1).c_str());
    }
    std::printf("stick\t%.9g\t%.9g\t%d\n", world.get_float(runtime.interaction, "UIJoystickDeadZone"),
                world.get_float(runtime.interaction, "AxisRepeatDelay"), world.get_bool(runtime.interaction, "bCaptureUnprocessedInput"));
    {
        auto& scenes = *reinterpret_cast<ScriptArray*>(runtime.client->props + apt::find_property(runtime.client->cls, "ActiveScenes")->offset);
        array_resize(scenes, 1, sizeof scene);
        std::memcpy(scenes.data, &scene, sizeof scene);
    }
    d.tree();
    // The whole of it as when a scene opens, with one seed in four; else one part after the other.
    const bool whole = seed_given % 4 == 3;
    if (whole) {
        if (seed_given % 8 == 7) world.set_byte(scene, "SceneInputMode", 4);  // all four players
        ui::track_players(runtime, scene);
        for (auto* o : d.list) world.set_bool(o, "bInitialized", false);
        telling = true;
        d.answers = 0;
        std::printf("do\twhole\t0\t%d\n", world.get_byte(scene, "SceneInputMode"));
        runtime.ops(scene).initialize(runtime, scene, nullptr, nullptr);
        for (auto* o : d.list) {
            std::printf("made\t%d", d.id(o));
            for (auto* state : d.objects(o, "InactiveStates")) std::printf("\t%s", d.name(state).c_str());
            std::printf("\n");
        }
    }
    for (auto* o : d.list) {
        if (whole) break;
        ui::track_players(runtime, o);
        std::printf("do\tmake\t%d\n", d.id(o));
        ui::make_states(runtime, o);
        std::printf("made\t%d", d.id(o));
        for (auto* state : d.objects(o, "InactiveStates")) std::printf("\t%s", d.name(state).c_str());
        std::printf("\n");
    }
    auto next = [&](uint32_t below) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 12) % below;
    };
    const auto& types = runtime.impl().types;
    Class* const kinds[] = {types.enabled, types.disabled, types.focused, types.active, types.pressed};
    telling = true;
    if (!whole) d.answers = 0;
    for (auto* o : d.list) {
        if (whole) break;
        std::printf("do\tfirst\t%d\n", d.id(o));
        ui::enter_first_state(runtime, o, 0);
    }
    d.show();
    std::printf("do\tnavigation\t0\n");
    ui::rebuild_navigation(runtime, scene);
    d.links();
    for (int i = 0; i < count; ++i) {
        auto* o = d.list[next(uint32_t(d.list.size()))];
        const auto& ops = runtime.ops(o);
        const uint32_t what = next(tabs.empty() ? 27 : 39);
        if (what >= 27) {
            auto* tab = tabs[next(uint32_t(tabs.size()))];
            const auto& own = runtime.ops(tab);
            const uint32_t order = next(12);
            const char* const orders[] = {"first", "last", "next", "previous", "way", "from"};
            if (order < 6) {
                auto* near = ui::parent_of(runtime, tab);
                Object* const senders[] = {nullptr, near, tabs[next(uint32_t(tabs.size()))], tabs[next(uint32_t(tabs.size()))], o};
                auto* sender = senders[next(5)];
                const auto face = ui::Face(next(4));
                std::printf("do\ttab\t%d\t%s\t%d\t%d\n", d.id(tab), orders[order], d.id(sender), int(face));
                const bool done = order < 2   ? own.focus_first(runtime, tab, sender, 0, order == 0)
                                  : order < 4 ? own.next_control(runtime, tab, sender, 0, order == 2)
                                  : order < 5 ? own.navigate(runtime, tab, sender, face, 0)
                                              : own.set_focus(runtime, tab, sender, 0);
                std::printf("answer\t%d\n", done);
            } else if (order < 9) {
                while (!apt::is_a(tab, "UITabButton")) tab = tabs[next(uint32_t(tabs.size()))];
                auto* type = linker.find_class("Engine.UIState_TargetedTab");
                std::printf("do\t%s\t%d\tUIState_TargetedTab\n", order < 8 ? "activate" : "deactivate", d.id(tab));
                const bool done = order < 8 ? ui::activate_class(runtime, tab, type, 0) : ui::deactivate_class(runtime, tab, type, 0);
                std::printf("answer\t%d\n", done);
            } else {
                // What the scripts ask, through the natives themselves.
                const char* ask = apt::is_a(tab, "UITabControl") ? (order == 9 ? "GetPageCount" : order == 10 ? "GetPageAtIndex" : "FindTargetedTab")
                                  : apt::is_a(tab, "UITabPage")  ? "GetOwnerTabControl"
                                  : order == 9                   ? "IsTargeted" : "CanActivateButton";
                const int32_t given = std::strcmp(ask, "GetPageAtIndex") ? 0 : int32_t(next(6)) - 1;
                std::printf("do\task\t%d\t%s\t%d\n", d.id(tab), ask, given);
                int32_t number = 0;
                Object* object = nullptr;
                bool is_object = false;
                int32_t place = 0;
                world.event_parms(tab, ask, [&](Function* fn, uint8_t* parms) { ui::write_args(fn, parms, {given}); },
                    [&](Function* fn, const uint8_t* parms) {
                        const auto* at = parms + fn->return_prop->offset;
                        is_object = fn->return_prop->pk == PropKind::Object;
                        if (is_object) std::memcpy(&object, at, sizeof object);
                        else if (fn->return_prop->pk == PropKind::Bool) number = bool_get(fn->return_prop, at);
                        else std::memcpy(&number, at, sizeof number);
                        if (!std::strcmp(ask, "IsTargeted")) std::memcpy(&place, parms + 4, sizeof place);  // its second argument
                    });
                std::printf("told\t%d\t%d\n", is_object ? d.id(object) : number, place);
            }
        } else if (what < 6) {
            auto* type = kinds[next(5)];
            std::printf("do\t%s\t%d\t%s\n", what < 4 ? "activate" : "deactivate", d.id(o), names().str(type->name).c_str());
            const bool done = what < 4 ? ui::activate_class(runtime, o, type, 0) : ui::deactivate_class(runtime, o, type, 0);
            std::printf("answer\t%d\n", done);
        } else if (what < 11) {
            std::printf("do\tfocus\t%d\n", d.id(o));
            std::printf("answer\t%d\n", ops.set_focus(runtime, o, nullptr, 0));
        } else if (what < 13) {
            const auto count = ui::children_of(runtime, o).num;
            auto* child = count ? ui::child_of(runtime, o, int32_t(next(uint32_t(count)))) : nullptr;
            std::printf("do\tfocus_child\t%d\t%d\n", d.id(o), d.id(child));
            std::printf("answer\t%d\n", ops.set_focus_to_child(runtime, o, child, 0));
        } else if (what < 14) {
            std::printf("do\tkill_focus\t%d\n", d.id(o));
            std::printf("answer\t%d\n", ops.kill_focus(runtime, o, nullptr, 0));
        } else if (what >= 24) {  // the same through an operation of a sequence, with targets of any kind
            const char* const path = what == 24 ? "Engine.UIAction_SetFocus" : "Engine.UIAction_ActivateState";
            auto* op = vm.new_object(linker.find_class(path), scene, names().make(path));
            auto& targets = *reinterpret_cast<ScriptArray*>(op->props + apt::find_property(op->cls, "Targets")->offset);
            array_resize(targets, int32_t(1 + next(3)), sizeof(Object*));
            for (int32_t k = 0; k < targets.num; ++k)
                static_cast<Object**>(targets.data)[k] =
                    !next(8) ? nullptr : k == 0 ? o : next(6) ? d.list[next(uint32_t(d.list.size()))] : scene;
            world.set_bool(op, "bAutoTargetOwner", false);
            world.set_bool(op, "bCallHandler", false);
            const int32_t player = 0;
            std::memcpy(op->props + apt::find_property(op->cls, "PlayerIndex")->offset, &player, sizeof player);
            Object* state = nullptr;
            const auto own = d.objects(o, next(2) ? "StateStack" : "InactiveStates");
            if (what == 26 && !own.empty()) state = own[next(uint32_t(own.size()))];
            auto* type = kinds[next(5)];
            if (what > 24) {
                std::memcpy(op->props + apt::find_property(op->cls, "StateType")->offset, &type, sizeof type);
                world.set_object(op, "TargetState", state);
            }
            std::printf("do\tact\t0\t%s\t%s\t%s", path + 7, names().str(type->name).c_str(), state ? d.who(state).c_str() : "-");
            for (int32_t k = 0; k < targets.num; ++k) std::printf("\t%d", d.id(static_cast<Object**>(targets.data)[k]));
            std::printf("\n");
            ui::action_ops(runtime, op).activated(runtime, op);
            std::printf("answer\t%d\n", what > 24 && apt::property(op, "OutputLinks").element(1).field("bHasImpulse").flag());
        } else if (what >= 16) {
            ui::InputEvent event;
            event.key = next(3) ? keys[next(uint32_t(keys.size()))] : names().make("XboxTypeS_A");
            // The console has no mouse, whose place the PC program would ask.
            if (names().str(event.key).find("MouseButton") != std::string::npos) event.key = names().make("XboxTypeS_A");
            event.event = ui::KeyEvent(next(4));
            const int mode = next(5) ? 4 : int(next(6));
            world.set_byte(scene, "SceneInputMode", uint8_t(mode));
            ui::update_input(runtime);
            if (what < 18) {
                event.modifiers = next(8);
                std::printf("do\tkey\t0\t%s\t%d\t%d\t%u\n", names().str(event.key).c_str(), int(event.event), mode, event.modifiers);
                std::printf("answer\t%d\n", ui::scene_input(runtime, scene, event));
            } else if (what < 20) {
                std::printf("do\tpress\t0\t%s\t%d\t%d\n", names().str(event.key).c_str(), int(event.event), mode);
                std::printf("answer\t%d\n", runtime.key(event.key, event.event, 1.f, 0.f));
            } else {
                static Name axis = sticks[2];
                static const float amounts[] = {0.f, 0.5f, 0.95f, -0.95f, 1.f, -1.f};
                static float amount = 0.f;
                if (!next(4)) axis = sticks[next(uint32_t(sticks.size()))];
                if (!next(2)) amount = amounts[next(6)];
                const float passed = float(next(20)) * 0.01f + 0.003f;  // never just the delay of a repeat
                ui::pass_time(runtime, passed);
                std::printf("do\tstick\t0\t%s\t%.9g\t%d\t%.9g\n", names().str(axis).c_str(), amount, mode, passed);
                std::printf("answer\t%d\n", runtime.key(axis, ui::KeyEvent::Axis, amount, passed));
            }
        } else {
            const bool on = next(3) != 0;
            std::printf("do\tenable\t%d\t%d\n", d.id(o), on);
            std::printf("answer\t%d\n", ops.set_enabled(runtime, o, on, 0));
        }
        d.show();
        d.listeners(keys);
        std::printf("quiet\n");
        // What a script gets that asks one widget, without arguments.
        auto* asked = d.list[next(uint32_t(d.list.size()))];
        for (const char* question : {"IsEnabled", "IsFocused"}) {
            const uint8_t code[] = {EX_Nothing, EX_Nothing, EX_EndFunctionParms};
            Frame frame;
            frame.object = asked;
            frame.code = code;
            frame.code_size = sizeof code;
            uint32_t yes = 0;
            const auto* function = linker.find((std::string("Engine.UIScreenObject.") + question).c_str(), "Function");
            vm.native_of(static_cast<const Function*>(function))(vm, frame, asked, reinterpret_cast<uint8_t*>(&yes));
            std::printf("do\task\t%d\t%s\n", d.id(asked), question);
            std::printf("answer\t%d\n", yes != 0);
        }
        if (i % 16 == 15) {
            std::printf("do\tnavigation\t0\n");
            ui::rebuild_navigation(runtime, scene);
            d.links();
        }
    }
    // What the ties of the widgets become, the state handed down to the children, and the meanings of keys that a scene has.
    const auto widgets = [&] {
        std::vector<Object*> out;
        for (auto* o : d.list)
            if (ui::is_widget(runtime, o)) out.push_back(o);
        return out;
    }();
    std::printf("viewport\t%.9g\t%.9g\n", runtime.viewport()[0], runtime.viewport()[1]);
    for (auto* o : d.list) world.set_bool(o, "bInitialized", d.id(o) % 5 != 1);
    // A tie goes to a widget that was made before, so that no ring of ties can form: the PC never ends in one.
    for (auto* o : widgets)
        for (int face = 0; face < 4; ++face) {
            auto& dock = ui::dock_of(runtime, o);
            dock.target[face] = nullptr;
            dock.target_face[face] = 4;
            dock.padding[face] = float(int(next(401)) - 200) / 8.f;
            dock.padding_scale[face] = ui::PadScale(next(5));
        }
    d.ties(widgets, "tied");
    for (int i = 0; !widgets.empty() && i < count; ++i) {
        const uint32_t what = next(8);
        for (const char* flag : {"bUpdateDockingStack", "bUpdateScenePositions"}) world.set_bool(scene, flag, false);
        if (what < 2) {
            auto* o = d.list[next(uint32_t(d.list.size()))];
            const bool force = next(3) != 0;
            std::printf("do\tbelow\t%d\t%d\n", d.id(o), force);
            bool any = false;
            world.event_parms(o, "ConditionalPropagateEnabledState",
                              [&](Function* fn, uint8_t* parms) { ui::write_args(fn, parms, {0, force}); },
                              [&](Function* fn, const uint8_t* parms) { any = bool_get(fn->return_prop, parms + fn->return_prop->offset); });
            std::printf("answer\t%d\n", any);
            d.show();
        } else if (what == 2) {
            ui::InputEvent event;
            event.key = names().make("XboxTypeS_A");
            const char* const meanings[] = {"Clicked", "Consume", "NavFocusUp", "NavFocusDown", "NextControl"};
            event.alias = names().make(meanings[next(5)]);
            event.event = ui::KeyEvent(next(4));
            std::printf("do\tmeaning\t0\t%s\t%d\n", names().str(event.alias).c_str(), int(event.event));
            std::printf("answer\t%d\n", runtime.ops(scene).input_key(runtime, scene, event));
            d.show();
        } else {
            auto* o = widgets[next(uint32_t(widgets.size()))];
            auto* target = next(6) ? d.list[next(uint32_t(d.id(o)) + 1)] : nullptr;
            int face = int(next(4)), target_face = int(next(5));
            if (next(6) == 0) {  // back to one that follows this very edge: refused
                for (auto* other : widgets)
                    for (int side = 0; side < 4; ++side)
                        if (const auto& dock = ui::dock_of(runtime, other); dock.target[side] == o && dock.target_face[side] < 4 && other != o)
                            target = other, target_face = side, face = dock.target_face[side];
            }
            const int scale = int(next(5));
            const float padding = float(int(next(4001)) - 2000) / 64.f;
            const bool change = next(2) != 0;
            std::printf("do\ttie\t%d\t%d\t%d\t%d\t%.9g\t%d\t%d\n", d.id(o), face, d.id(target), target_face, padding, scale, change);
            bool done = false;
            world.event_parms(o, "SetDockParameters",
                              [&](Function* fn, uint8_t* parms) { ui::write_args(fn, parms, {face, target, target_face, padding, scale, change}); },
                              [&](Function* fn, const uint8_t* parms) { done = bool_get(fn->return_prop, parms + fn->return_prop->offset); });
            std::printf("answer\t%d\n", done);
            std::printf("asked\t%d\t%d\n", world.get_bool(scene, "bUpdateDockingStack"), world.get_bool(scene, "bUpdateScenePositions"));
            d.ties({o}, "ties");
        }
    }
    // Another size of the screen: random places in random units, one widget told, and the places of all of them after it.
    const auto places = [&](const char* tag) {
        for (auto* o : d.list) {
            const auto& at = ui::position_of(runtime, o);
            std::printf("%s\t%d", tag, d.id(o));
            for (int face = 0; face < 4; ++face) {
                uint32_t bits;
                std::memcpy(&bits, &at.value[face], sizeof bits);
                std::printf("\t%u %d %d", bits, int(at.scale[face]), at.invalid[face] != 0);
            }
            std::printf("\t%d\t%u\n", at.aspect, ui::is_widget(runtime, o) ? ui::dock_of(runtime, o).locks & 3u : 0u);
        }
    };
    for (int i = 0; i < count / 4; ++i) {
        for (auto* o : d.list) {
            auto& at = ui::position_of(runtime, o);
            for (int face = 0; face < 4; ++face) {
                at.scale[face] = ui::is_widget(runtime, o) ? ui::Scale(1 + next(6)) : ui::Scale::PixelViewport;
                const bool part = at.scale[face] >= ui::Scale::PercentViewport;
                at.value[face] = ui::is_widget(runtime, o) ? float(1 + next(1000)) / (part ? 1000.f : 2.f) + (face < 2 ? 0.f : part ? 1.f : 500.f)
                                                           : face < 2 ? 0.f : runtime.viewport()[face - 2];
                at.invalid[face] = 0;
            }
            at.aspect = uint8_t(next(3));
            if (ui::is_widget(runtime, o)) ui::dock_of(runtime, o).locks = next(4);
        }
        places("place");
        const float sizes[][2] = {{1280.f, 720.f}, {960.f, 544.f}, {1024.f, 768.f}, {1920.f, 1080.f}};
        const auto* before = sizes[next(4)];
        const auto* now = sizes[next(4)];
        auto* o = widgets[next(uint32_t(widgets.size()))];
        std::memcpy(scene->props + runtime.impl().fields.viewport, now, 2 * sizeof(float));
        std::printf("do\tsize\t%d\t%.9g\t%.9g\t%.9g\t%.9g\n", d.id(o), before[0], before[1], now[0], now[1]);
        runtime.ops(o).resolution_changed(runtime, o, before, now);
        places("placed");
        for (int k = 0; k < 4; ++k) {
            auto* of = d.list[next(uint32_t(d.list.size()))];
            const bool vertical = next(2) != 0, no_padding = next(2) != 0;
            const auto unit = ui::Scale(1 + next(6));
            std::printf("do\textent\t%d\t%d\t%d\t%d\n", d.id(of), int(vertical), int(unit), int(no_padding));
            const float value = ui::get_extent(runtime, of, vertical, unit, no_padding);
            uint32_t bits;
            std::memcpy(&bits, &value, sizeof bits);
            std::printf("told\t0\t%u\n", bits);
        }
        places("place");
        auto* panel = d.list[next(uint32_t(d.list.size()))];
        const bool vertical = next(2) != 0;
        const int where = int(next(3));
        std::printf("do\talign\t%d\t%d\t%d\n", d.id(panel), int(vertical), where);
        ui::align_children(runtime, panel, vertical, uint8_t(where));
        places("placed");
        d.ties(widgets, "ties");
        // The place of one face of a panel, from what its widgets know already: some faces are done, some are not.
        std::vector<Object*> panels;
        for (auto* one : widgets)
            if (apt::is_a(one, "UIContainer") && !apt::is_a(one, "UISafeRegionPanel")) panels.push_back(one);
        if (panels.empty()) continue;
        for (auto* one : widgets) {
            auto& at = ui::position_of(runtime, one);
            for (int face = 0; face < 4; ++face) {
                ui::dock_of(runtime, one).resolved[face] = next(2) != 0;
                ui::bounds_of(runtime, one)[face] = next(6) ? float(next(2000)) / 2.f : 0.f;
                at.invalid[face] = next(3) == 0;
            }
        }
        for (auto* one : panels) {
            auto* align = world.get_object(one, "AutoAlignment");
            if (!align) {  // no page of the game has one
                align = vm.new_object(linker.find_class("Engine.UIComp_AutoAlignment"), one, names().make("Align"));
                world.set_object(one, "AutoAlignment", align);
            }
            const uint8_t sides[2] = {uint8_t(next(4)), uint8_t(next(4))};
            std::memcpy(const_cast<uint8_t*>(apt::property(align, "HorzAlignment").data), &sides[0], 1);
            std::memcpy(const_cast<uint8_t*>(apt::property(align, "VertAlignment").data), &sides[1], 1);
            std::printf("aligned\t%d\t%d\t%d\n", d.id(one), sides[0], sides[1]);
        }
        const auto solved = [&](const char* tag) {
            for (auto* one : widgets) {
                std::printf("%s\t%d", tag, d.id(one));
                for (int face = 0; face < 4; ++face) {
                    uint32_t bits;
                    std::memcpy(&bits, &ui::bounds_of(runtime, one)[face], sizeof bits);
                    std::printf("\t%d %u", int(ui::dock_of(runtime, one).resolved[face] != 0), bits);
                }
                std::printf("\n");
            }
        };
        places("place");
        solved("solve");
        auto* chosen = panels[next(uint32_t(panels.size()))];
        const auto face = ui::Face(next(4));
        std::printf("do\tresolve\t%d\t%d\n", d.id(chosen), int(face));
        runtime.ops(chosen).resolve_face(runtime, chosen, face);
        places("placed");
        d.ties(widgets, "ties");
        solved("solved");
    }
    telling = false;
    ui::InputEvent out;
    out.alias = names().make("CloseScene");
    out.event = ui::KeyEvent::Released;
    std::printf("do\tmeaning\t0\tCloseScene\t%d\n", int(out.event));
    runtime.ops(scene).input_key(runtime, scene, out);
    std::printf("closed\t%d\n", apt::property(runtime.client, "ActiveScenes").array().num == 0);
    return 0;
}

// Random animations on a picture and a label, with the values before and after one step of time, for
// tools/ui_tree_bench/anim.py. Reals are written as the numbers of their bits.
int animate(Linker& linker, uint32_t seed, int count) {
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    ui::Runtime runtime(world, vm);
    std::string error;
    if (!runtime.bind_layout(&error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    ui::add_base(runtime);
    runtime.impl().probe = [&](Object*, const std::string& what, bool*) {
        std::printf("call\t%s\n", what.c_str());
        return true;
    };
    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    const auto real = [&] { return float(dice(4001)) / 1000.f - 1.f; };
    const auto put = [](const apt::Value& to, auto value) {
        if (to.data) std::memcpy(const_cast<uint8_t*>(to.data), &value, sizeof value);
    };
    const auto bits = [](float v) {
        uint32_t n;
        std::memcpy(&n, &v, sizeof n);
        return n;
    };
    const auto made = [&](const char* path) { return vm.new_object(linker.find_class(path), nullptr, names().make(path)); };
    const auto grow = [](const apt::Value& list, int32_t n) {
        array_resize(*reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(list.data)), n,
                     prop_element_stride(prop_inner(list.property)));
    };
    const auto flag = [&](const apt::Value& to, bool on) { bool_set(to.property, const_cast<uint8_t*>(to.data), on); };
    const char* const parts[] = {"R", "G", "B", "A"};
    for (int n = 0; n < count; ++n) {
        const bool image = dice(3) != 0;
        auto* o = made(image ? "Engine.UIImage" : "Engine.UILabel");
        auto* component = made(image ? "Engine.UIComp_DrawImage" : "Engine.UIComp_DrawString");
        world.set_object(o, image ? "ImageComponent" : "StringRenderComponent", component);
        const auto custom = apt::property(component, image ? "StyleCustomization" : "TextStyleCustomization");
        const auto told = [&](const char* when) {
            const auto* v = reinterpret_cast<const uint32_t*>(custom.data);  // the colour, then at 7 what counts
            std::printf("%s\t%u\t%u\t%u\t%u\t%u\t%u\n", when, bits(world.get_float(o, "Opacity")), v[0], v[1], v[2], v[3],
                        v[7] & 1);
        };
        world.set_float(o, "Opacity", real());
        std::printf("widget\t%s\n", image ? "image" : "label");
        const auto stack = apt::property(o, "AnimStack");
        grow(stack, 1 + int32_t(dice(3)));
        for (int32_t i = 0; i < stack.array().num; ++i) {
            auto* sequence = made("Engine.UIAnimationSeq");
            const auto entry = stack.element(i);
            const float length = float(1 + dice(8)) / 4.f, rate = dice(4) ? 1.f : float(1 + dice(30)) / 10.f;
            const float at = float(dice(1000)) / 1000.f * length;
            const bool playing = dice(5) != 0, loops = dice(2) != 0;
            world.set_float(sequence, "SeqDuration", length);
            put(entry.field("SeqRef"), sequence);
            put(entry.field("PlaybackRate"), rate);
            put(entry.field("AnimTime"), at);
            flag(entry.field("bIsPlaying"), playing);
            flag(entry.field("bIsLooping"), loops);
            std::printf("entry\t%u\t%u\t%u\t%d\t%d\n", bits(length), bits(rate), bits(at), playing, loops);
            const auto tracks = apt::property(sequence, "Tracks");
            grow(tracks, 1 + int32_t(dice(2)));
            for (int32_t k = 0; k < tracks.array().num; ++k) {
                const auto track = tracks.element(k);
                put(track.field("TrackType"), uint8_t(5 + dice(2)));
                std::printf("track\t%d\n", int(track.field("TrackType").as<uint8_t>(PropKind::Byte)));
                const auto keys = track.field("KeyFrames");
                grow(keys, 1 + int32_t(dice(7)));
                const int32_t last = keys.array().num - 1;
                for (int32_t j = 0; j <= last; ++j) {
                    const auto key = keys.element(j);
                    // The last mark is the end, or a little before it.
                    put(key.field("TimeMark"), last ? float(j) / float(last) * (j == last && dice(3) == 0 ? .9f : 1.f) : float(dice(2)));
                    put(key.field("Data").field("DestAsFloat"), real());
                    for (const char* part : parts) put(key.field("Data").field("DestAsColor").field(part), real());
                    std::printf("key\t%u\t%u", bits(key.field("TimeMark").as<float>(PropKind::Float)),
                                bits(key.field("Data").field("DestAsFloat").as<float>(PropKind::Float)));
                    for (const char* part : parts)
                        std::printf("\t%u", bits(key.field("Data").field("DestAsColor").field(part).as<float>(PropKind::Float)));
                    std::printf("\n");
                }
            }
        }
        told("before");
        for (int step = 0; step < 3; ++step) {
            const float dt = float(dice(600)) / 1000.f;
            std::printf("step\t%u\n", bits(dt));
            ui::tick_animation(runtime, o, dt);
            told("after");
            for (int32_t i = 0; i < stack.array().num; ++i)
                std::printf("at\t%u\t%d\n", bits(stack.element(i).field("AnimTime").as<float>(PropKind::Float)),
                            stack.element(i).field("LoopCount").as<int32_t>(PropKind::Int));
        }
    }
    return 0;
}

// Random sequences, and the state of every operation after each event and each step of time, for
// tools/ui_tree_bench/sequences.py.
int sequences(Linker& linker, uint32_t seed, int count) {
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    ui::Runtime runtime(world, vm);
    std::string error;
    if (!runtime.bind_layout(&error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    ui::add_base(runtime);
    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    const auto made = [&](const char* path, Object* outer = nullptr) {
        return vm.new_object(linker.find_class(path), outer, names().make(path));
    };
    const auto grow = [&](Object* o, const char* list, int32_t n) {
        const auto at = apt::property(o, list);
        array_resize(*reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(at.data)), n, prop_element_stride(prop_inner(at.property)));
    };
    const auto put = [](const apt::Value& to, auto value) {
        if (to.data) std::memcpy(const_cast<uint8_t*>(to.data), &value, sizeof value);
    };
    const auto flag = [](const apt::Value& to, bool on) {
        if (to.data) bool_set(to.property, const_cast<uint8_t*>(to.data), on);
    };
    const auto integer = [](Object* o, const char* name) { return apt::property(o, name).as<int32_t>(PropKind::Int); };
    const auto bits = [](float v) {
        uint32_t n;
        std::memcpy(&n, &v, sizeof n);
        return n;
    };
    const auto delay = [&] { return dice(3) ? 0.f : float(1 + dice(6)) / 8.f; };
    const char* const types[] = {"Engine.UIEvent", "Engine.UIAction_SetFocus", "Engine.UIAction_ActivateState",
                                 "Engine.SeqCond_CompareInt", "TdGame.UIAction_TdMainMenuStickCaptionAnimation"};
    std::map<const Object*, int> number;
    const auto who = [&](const Object* o) { return o && number.count(o) ? number[o] : -1; };
    runtime.impl().probe = [&](Object* o, const std::string& what, bool*) {
        if (who(o) >= 0) std::printf("call\t%d\t%s\n", who(o), what.c_str());  // the handlers of the owner have no function
        return true;
    };
    for (int n = 0; n < count; ++n) {
        number.clear();
        runtime.impl().delayed.clear();
        auto* owner = made("Engine.UIObject");
        // A sequence, the one above it, and the one of a state inside it: what waits in that one waits in the sequence.
        auto* above = made("Engine.UISequence", owner);
        auto* sequence = made("Engine.UISequence", owner);
        auto* inside = made("Engine.UIStateSequence", owner);
        world.set_object(sequence, "ParentSequence", above);
        world.set_object(inside, "ParentSequence", sequence);
        std::printf("sequence\n");
        std::vector<Object*> ops;
        const int size = 3 + int(dice(7));
        for (int i = 0; i < size; ++i) {
            const int type = i == 0 ? 0 : int(dice(5));
            auto* its = dice(3) ? sequence : inside;
            auto* op = made(types[type], its);
            number[op] = i;
            ops.push_back(op);
            world.set_object(op, "ParentSequence", its);
            for (const char* name : {"bLatentExecution", "bAutoActivateOutputLinks", "bCallHandler", "bAutoTargetOwner", "bIsDone"})
                if (const auto at = apt::property(op, name); at.data) flag(at, dice(3) != 0);
            // Without the handler the state action asks the widget for a state, and here it has none to give.
            if (type == 2) world.set_bool(op, "bCallHandler", true);
            if (type == 1) world.set_bool(op, "bAutoTargetOwner", false);
            grow(op, "InputLinks", 1 + int32_t(dice(2)));
            grow(op, "OutputLinks", type == 3 ? 5 : 2 + int32_t(dice(2)));
            grow(op, "VariableLinks", 0);
            if (type == 0) put(apt::property(op, "MaxTriggerCount"), int32_t(dice(4)));
            if (type == 3) {
                put(apt::property(op, "ValueA"), int32_t(dice(3)));
                put(apt::property(op, "ValueB"), int32_t(dice(3)));
            }
            const auto on = [&](const char* name) { return int(apt::property(op, name).flag()); };
            std::printf("op\t%s\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\n", names().str(op->cls->name).c_str(),
                        on("bLatentExecution"), on("bAutoActivateOutputLinks"), on("bCallHandler"), on("bAutoTargetOwner"),
                        on("bIsDone"), integer(op, "MaxTriggerCount"), integer(op, "ValueA"), integer(op, "ValueB"),
                        integer(op, "PlayerIndex"), integer(op, "GamepadID"), int(its == inside));
        }
        for (auto* op : ops) {
            for (const char* list : {"InputLinks", "OutputLinks"}) {
                const auto links = apt::property(op, list);
                for (int32_t i = 0; i < links.array().num; ++i) {
                    const auto link = links.element(i);
                    flag(link.field("bDisabled"), dice(6) == 0);
                    put(link.field("ActivateDelay"), delay());
                    std::printf("link\t%d\t%s\t%d\t%u", who(op), list, int(link.field("bDisabled").flag()),
                                bits(link.field("ActivateDelay").as<float>(PropKind::Float)));
                    if (const auto to = link.field("Links"); to.data) {
                        array_resize(*reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(to.data)), int32_t(dice(3)),
                                     prop_element_stride(prop_inner(to.property)));
                        for (int32_t k = 0; k < to.array().num; ++k) {
                            auto* next = ops[dice(uint32_t(size))];
                            const int32_t input = int32_t(dice(uint32_t(apt::property(next, "InputLinks").array().num)));
                            put(to.element(k).field("LinkedOp"), next);
                            put(to.element(k).field("InputLinkIdx"), input);
                            std::printf("\t%d\t%d", who(next), input);
                        }
                    }
                    std::printf("\n");
                }
            }
        }
        for (int step = 0; step < 8; ++step) {
            if (dice(4) == 0)
                for (auto* op : ops)
                    if (const auto done = apt::property(op, "bIsDone"); done.data) {
                        flag(done, dice(2) != 0);
                        std::printf("done\t%d\t%d\n", who(op), int(done.flag()));
                    }
            std::printf("enabled");
            for (auto* o : {above, sequence, inside}) {
                world.set_bool(o, "bEnabled", dice(6) != 0);
                std::printf("\t%d", int(world.get_bool(o, "bEnabled")));
            }
            std::printf("\n");
            if (step % 2 == 0) {
                Object* event = ops[0];
                for (auto* op : ops)
                    if (apt::is_a(op, "UIEvent") && dice(2)) event = op;
                const bool now = dice(2) != 0;
                std::printf("fire\t%d\t%d\n", who(event), now);
                const bool ran = ui::activate_event(runtime, event, 0, owner, owner, now);
                std::printf("ran\t%d\n", ran);
            } else {
                const float dt = float(1 + dice(8)) / 16.f;
                std::printf("tick\t%u\n", bits(dt));
                ui::tick_sequence(runtime, sequence, dt);
            }
            for (auto* op : ops) {
                std::printf("is\t%d\t%d\t%d\t%d\t%d\t", who(op), int(world.get_bool(op, "bActive")), integer(op, "ActivateCount"),
                            integer(op, "PlayerIndex"), integer(op, "GamepadID"));
                for (const char* list : {"InputLinks", "OutputLinks"})
                    for (int32_t i = 0; i < apt::property(op, list).array().num; ++i)
                        std::printf("%d", int(apt::property(op, list).element(i).field("bHasImpulse").flag()));
                std::printf("\n");
            }
            std::printf("waits");
            const auto active = apt::property(sequence, "ActiveSequenceOps").array();
            for (int32_t i = 0; i < active.num; ++i) std::printf("\t%d", who(static_cast<Object**>(active.data)[i]));
            std::printf("\ndelayed");
            for (const auto& d : runtime.impl().delayed)
                std::printf("\t%d %d %d %u", who(d.from), who(d.op), d.input, bits(d.left));
            std::printf("\n");
        }
    }
    return 0;
}

// Random openings and closings of empty scenes, with the calls to script that they make and what stays open, for
// tools/ui_tree_bench/stack.py.
int stack(Linker& linker, uint32_t seed, int count) {
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    ui::Runtime runtime(world, vm);
    std::string error;
    if (!runtime.bind_layout(&error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    ui::add_base(runtime);
    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    runtime.client = vm.new_object(linker.find_class("TdGame.TdGameUISceneClient"), nullptr, names().make("Client"));
    runtime.impl().player = vm.new_object(linker.find_class("Engine.LocalPlayer"), nullptr, names().make("Player"));
    runtime.interaction = vm.new_object(linker.find_class("TdGame.TdUIInteraction"), nullptr, names().make("Interaction"));
    std::map<const Object*, int> number;
    const auto who = [&](const Object* o) { return o && number.count(o) ? number[o] : -1; };
    int left = 0;  // calls until a script changes the list of scenes
    std::function<void()> change;
    runtime.impl().probe = [&](Object* o, const std::string& what, bool* result) {
        if (result) *result = true;
        if (what.rfind("On", 0) != 0 && what.rfind("Scene", 0) != 0 && what.rfind("sound", 0) != 0 &&
            what != "ActivateBGSaturation" && what != "ConditionalPause" && what != "PreventClose" && what.rfind("Provider", 0) != 0) return true;
        std::string given;
        if (what.rfind("sound", 0) != 0)
            for (const auto& arg : *runtime.impl().given)
                if (arg.kind == ui::Arg::Flag) given += arg.number ? " 1" : " 0";
                else if (arg.kind == ui::Arg::Reference) given += " " + std::to_string(who(arg.object));
                else if (arg.kind == ui::Arg::Real) {
                    uint32_t bits;
                    std::memcpy(&bits, &arg.real, sizeof bits);
                    given += " " + std::to_string(bits);
                }
        std::printf("call\t%d\t%s%s\n", who(o), what.c_str(), given.c_str());
        if ((what == "OnPreTick" || what == "OnPostTick") && left && --left == 0) change();
        return true;
    };
    for (int n = 0; n < count; ++n) {
        number.clear();
        array_resize(*reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(apt::property(runtime.client, "ActiveScenes").data)), 0,
                     sizeof(Object*));
        runtime.impl().pause_due = false;
        world.set_object(runtime.client, "DiskAccessScene", nullptr);
        std::vector<Object*> scenes;
        std::printf("round\n");
        auto* cursor = reinterpret_cast<int32_t*>(const_cast<uint8_t*>(apt::property(runtime.client, "MousePosition").data));
        cursor[0] = int32_t(dice(4000)) - 1000, cursor[1] = int32_t(dice(4000)) - 1000;
        std::printf("cursor\t%d\t%d\n", cursor[0], cursor[1]);
        int32_t at[2] = {};
        const bool known = ui::cursor_position(runtime, at[0], at[1]);
        std::printf("cursor_is\t%d\t%d\t%d\n", known, at[0], at[1]);
        for (int i = 0; i < 8; ++i) {  // the last two for the place beside the stack
            auto* scene = vm.new_object(linker.find_class(i == 6 ? "TdGame.TdUIScene_LoadIndicator" : "TdGame.TdUIScene"), runtime.client,
                                        names().make("Scene"));
            if (i == 6) world.set_bool(scene, "bIsLoadingLevel", dice(2) != 0);
            number[scene] = i;
            scenes.push_back(scene);
            const std::string tag = "Tag" + std::to_string(i == 5 ? 0 : i);  // two of them have the same tag
            world.set_name(scene, "SceneTag", names().make(tag));
            world.set_bool(scene, "bInitialized", true);
            std::printf("scene\t%s", tag.c_str());
            for (const char* name : {"bPauseGameWhileActive", "bExemptFromAutoClose", "bSaveSceneValuesOnClose"}) {
                world.set_bool(scene, name, dice(3) == 0);
                std::printf("\t%d", int(world.get_bool(scene, name)));
            }
            for (const auto& byte : {std::pair<const char*, int>{"SaturateBackground", 3}, {"SceneInputMode", 6}}) {
                const uint8_t value = uint8_t(dice(uint32_t(byte.second)));
                std::memcpy(const_cast<uint8_t*>(apt::property(scene, byte.first).data), &value, 1);
                std::printf("\t%d", int(value));
            }
            for (const char* name : {"SceneOpenedCue", "SceneClosedCue"}) {
                world.set_name(scene, name, names().make(dice(2) ? "CueA" : "CueB"));
                std::printf("\t%s", names().str(world.get_name(scene, name)).c_str());
            }
            for (const char* name : {"OnSceneActivated", "OnSceneDeactivated", "OnTopSceneChanged"}) {
                ScriptDelegate bound{};
                if (dice(2)) bound.object = scene, bound.function = names().make(name);
                std::memcpy(const_cast<uint8_t*>(apt::property(scene, (std::string("__") + name + "__Delegate").c_str()).data),
                            &bound, sizeof bound);
                std::printf("\t%d", int(bound.object != nullptr));
            }
            std::printf("\t%d", i == 6 ? int(world.get_bool(scene, "bIsLoadingLevel")) : -1);
            std::printf("\n");
        }
        // The start of a game closes what is open. It comes last, and in some rounds a second scene opens before its end.
        const auto start = [&] {
            auto* op = vm.new_object(linker.find_class("TdGame.UIAction_TdCreateGame"), nullptr, names().make("Start"));
            const auto outputs = apt::property(op, "OutputLinks");
            array_resize(*reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(outputs.data)), 2,
                         prop_element_stride(prop_inner(outputs.property)));
            world.set_bool(op, "attemptLoad", dice(2) != 0);
            ui::set_text(op, "startLevelName", dice(2) ? "edge_p" : "");
            ui::set_text(op, "startCheckpointName", dice(2) ? "Start_of_level" : "");
            std::printf("start\t%d\t'%s\t'%s\n", int(world.get_bool(op, "attemptLoad")), ui::get_text(op, "startLevelName").c_str(),
                        ui::get_text(op, "startCheckpointName").c_str());
            runtime.command = [](const std::string& text) { std::printf("call\t-2\t%s\n", text.c_str()); };
            ui::action_ops(runtime, op).activated(runtime, op);
            std::printf("text\t'%s\n", ui::get_text(op, "ExecCmd").c_str());
            for (int i = 0; i < 2; ++i) {
                if (dice(3) == 0) {
                    Object* made = nullptr;
                    std::printf("before\t%d\n", 1);
                    runtime.open(scenes[1], 0, &made);
                }
                std::printf("update\n");
                const bool over = ui::action_ops(runtime, op).update(runtime, op, 0.f);
                std::printf("over\t%d", int(over));
                for (const char* name : {"done", "Success"}) std::printf("\t%d", int(world.get_bool(op, name)));
                for (int32_t k = 0; k < 2; ++k)
                    std::printf("\t%d", int(apt::property(op, "OutputLinks").element(k).field("bHasImpulse").flag()));
                std::printf("\n");
            }
        };
        // A provider that follows one object: any, or one of a class.
        auto* provider = vm.new_object(linker.find_class("Engine.UIDynamicDataProvider"), nullptr, names().make("Provider"));
        static const char* const kTypes[] = {nullptr, "TdGame.TdUIScene", "TdGame.TdUIScene_LoadIndicator", "Engine.LocalPlayer"};
        const uint32_t type = dice(4);
        if (kTypes[type]) {
            Object* const wanted = const_cast<Class*>(linker.find_class(kTypes[type]));
            std::memcpy(const_cast<uint8_t*>(apt::property(provider, "DataClass").data), &wanted, sizeof wanted);
        }
        std::printf("provider\t%u\n", type);
        for (int i = 0; i < 6; ++i) {
            const int source = int(dice(12)) - 4;  // below 0 the end, or no object
            std::printf("bind\t%d\n", source);
            bool done = true;
            if (source < -1) ui::unbind_provider(runtime, provider);
            else done = ui::bind_provider(runtime, provider, source < 0 ? nullptr : scenes[size_t(source)]);
            std::printf("bound\t%d\t%d\n", int(done), who(world.get_object(provider, "DataSource")));
        }
        for (int step = 0; step < 14; ++step) {
            if (step == 13) start();
            auto* scene = scenes[dice(6)];
            uint32_t what = dice(11);
            // The game opens a copy, never a scene that is open: then the PC reads behind the end of its list.
            if ((what < 3 || what == 9) && ui::scene_active(runtime, scene)) what = 3;
            static const char* const kOrders[] = {"open", "open", "open", "close", "tick", "tick", "disk", "undisk", "all", "open_by", "close_by"};
            // The sign of the disk is a scene of its own, which the stack does not hold.
            if (what == 6) scene = scenes[6 + dice(2)];
            const bool passes = (what == 4 || what == 5) && step % 2 == 0;
            // An action opens or closes the scene it names, or closes the scene that holds it.
            const bool named = dice(3) != 0, held = dice(2) != 0;
            if (what >= 9) std::printf("%s\t%d\t%d\t%d\n", kOrders[what], who(scene), int(named), int(held));
            else if (!passes) std::printf("%s\t%d\n", kOrders[what], who(scene));
            bool done = true;
            if (what >= 9) {
                auto* sequence = vm.new_object(linker.find_class("Engine.UISequence"), scene, names().make("Sequence"));
                auto* op = vm.new_object(linker.find_class(what == 9 ? "Engine.UIAction_OpenScene" : "Engine.UIAction_CloseScene"),
                                         sequence, names().make("Order"));
                world.set_object(op, "ParentSequence", sequence);
                const auto outputs = apt::property(op, "OutputLinks");
                array_resize(*reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(outputs.data)), 2,
                             prop_element_stride(prop_inner(outputs.property)));
                world.set_bool(op, "bAutoTargetOwner", held);
                world.set_bool(op, "bCallHandler", false);
                if (named) world.set_object(op, "Scene", scene);
                ui::action_ops(runtime, op).activated(runtime, op);
                std::printf("by\t%d", what == 9 ? who(world.get_object(op, "OpenedScene")) : -1);
                for (int32_t k = 0; k < 2; ++k)
                    std::printf("\t%d", int(apt::property(op, "OutputLinks").element(k).field("bHasImpulse").flag()));
                std::printf("\t%d\n", apt::property(op, "Targets").array().num);
            } else if (what == 8) {
                ui::close_all_scenes(runtime);
            } else if (what < 3) {
                Object* made = nullptr;
                runtime.open(scene, 0, &made);
                done = made != nullptr;
            } else if (what < 4) {
                done = runtime.close(scene);
            } else if (what == 6) {
                Object* made = nullptr;
                done = ui::open_disk_scene(runtime, scene, &made) && made;
            } else if (what == 7) {
                done = ui::close_disk_scene(runtime);
            } else if (!passes) {
                if (runtime.impl().pause_due) ui::tell_pause(runtime);
            } else {
                // A step of time. After some calls the list loses a scene, or gets one more.
                static const char* const kFlags[] = {"bUpdateDockingStack", "bUpdateScenePositions", "bUpdateNavigationLinks",
                                                     "bRefreshWidgetStyles", "bRefreshStringFormatting", "bIssuedPreRenderCallback"};
                const auto stand = [&](const char* kind) {
                    std::printf("%s", kind);
                    for (auto* one : scenes) {
                        int bits = 0;
                        for (int k = 0; k < 6; ++k) bits |= int(world.get_bool(one, kFlags[k])) << k;
                        std::printf("\t%d", bits);
                    }
                    std::printf("\n");
                };
                for (auto* one : scenes)
                    for (const char* flag : kFlags) world.set_bool(one, flag, dice(3) == 0);
                stand("flags");
                const float dt = float(1 + dice(400)) / 1000.f;
                const int place = int(dice(4)), extra = int(dice(6));
                left = int(dice(5));
                change = [&, place, extra] {
                    auto& list = *reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(apt::property(runtime.client, "ActiveScenes").data));
                    auto** at = static_cast<Object**>(list.data);
                    if (place < list.num) {
                        std::memmove(at + place, at + place + 1, size_t(list.num - place - 1) * sizeof *at);
                        array_resize(list, list.num - 1, sizeof(Object*));
                    } else if (std::find(at, at + list.num, scenes[size_t(extra)]) == at + list.num) {
                        array_resize(list, list.num + 1, sizeof(Object*));
                        static_cast<Object**>(list.data)[list.num - 1] = scenes[size_t(extra)];
                    }
                };
                std::printf("step\t%.9g\t%d\t%d\t%d\n", dt, left, place, extra);
                runtime.tick(dt);
                left = 0;
                stand("flagged");
            }
            std::printf("done\t%d\ndisk_is\t%d\nstack", done, who(world.get_object(runtime.client, "DiskAccessScene")));
            const auto list = apt::property(runtime.client, "ActiveScenes").array();
            for (int32_t i = 0; i < list.num; ++i) std::printf("\t%d", who(static_cast<Object**>(list.data)[i]));
            std::printf("\nactive\t%d", int(world.get_bool(runtime.interaction, "bProcessInput")));
            for (const uint32_t flag : {1u, 2u, 4u, 0x20u}) std::printf("\t%d", int(ui::interface_active(runtime, flag)));
            world.event_parms(runtime.client, "CanUnpauseInternalUI", [](Function*, uint8_t*) {}, [](Function* fn, const uint8_t* parms) {
                int32_t yes = 0;
                for (auto* p : fn->own_props)
                    if (p->prop_flags & CPF_ReturnParm) std::memcpy(&yes, parms + p->offset, sizeof yes);
                std::printf("\t%d", int(yes != 0));
            });
            std::printf("\n");
        }
    }
    return 0;
}

// The operations of these classes in the packages: the variables tied to them, and the outputs that lead somewhere.
// The fields of every object of a class, as the packages hold them.
int fields(Linker& linker, const std::string& type, const std::vector<std::string>& wanted) {
    const auto* cls = linker.find_class(type.c_str());
    if (!cls) return 1;
    for (const Object* o : linker.objects()) {
        if (!o || !o->props || !o->is_a(cls)) continue;
        std::printf("%s\t%s", names().str(o->cls->name).c_str(), o->path().c_str());
        for (const auto& name : wanted) {
            const auto v = apt::property(o, name.c_str());
            std::printf("\t%s=", name.c_str());
            const auto show = [](const apt::Value& x) {
                if (!x.data) return void(std::printf("?"));
                const auto kind = x.property->pk;
                if (kind == PropKind::Bool) std::printf("%d", x.flag());
                else if (kind == PropKind::Byte) std::printf("%d", *x.data);
                else if (kind == PropKind::Int) std::printf("%d", x.as<int32_t>(kind));
                else if (kind == PropKind::Float) std::printf("%g", x.as<float>(kind));
                else if (kind == PropKind::Name) std::printf("%s", names().str(x.as<Name>(kind)).c_str());
                else if (kind == PropKind::Str) std::printf("'%s'", str_get(*reinterpret_cast<const ScriptArray*>(x.data)).c_str());
                else if (kind == PropKind::Struct)
                    for (int32_t i = 0; i < x.property->elem_size; ++i) std::printf("%02x", x.data[i]);
                else if (x.object()) std::printf("%s", names().str(x.object()->name).c_str());
                else std::printf("-");
            };
            if (v.data && v.property->pk == PropKind::Array)
                for (int32_t i = 0; i < v.array().num; ++i) show(v.element(i)), std::printf(" ");
            else show(v);
        }
        std::printf("\n");
    }
    return 0;
}

// "menus" stands for every operation of a sequence of the interface.
int wires(Linker& linker, const std::vector<std::string>& types) {
    const auto of_menus = [&](const Object* op) {
        if (types[0] != "menus" || !apt::is_a(op, "SequenceOp")) return false;
        for (; op; op = op->outer)
            if (apt::is_a(op, "UISequence")) return true;
        return false;
    };
    for (const Object* op : linker.objects()) {
        if (!op || !op->cls || op->path().find("Default__") != std::string::npos) continue;
        if (std::find(types.begin(), types.end(), names().str(op->cls->name)) == types.end() && !of_menus(op)) continue;
        std::printf("%s\t%s", names().str(op->cls->name).c_str(), op->path().c_str());
        const auto variables = apt::property(op, "VariableLinks");
        for (int32_t i = 0; i < variables.array().num; ++i)
            if (const int32_t n = variables.element(i).field("LinkedVariables").array().num)
            {
                const auto* expected = variables.element(i).field("ExpectedType").object();
                std::printf("\t%s:%d %s", names().str(variables.element(i).field("PropertyName").as<Name>(PropKind::Name)).c_str(), n,
                            expected ? names().str(expected->name).c_str() : "nothing");
                for (int32_t k = 0; k < n; ++k) {
                    const auto* held = variables.element(i).field("LinkedVariables").element(k).object();
                    std::printf(" <%s", held ? names().str(held->cls->name).c_str() : "none");
                }
            }
        const auto outputs = apt::property(op, "OutputLinks");
        for (int32_t i = 0; i < outputs.array().num; ++i)
            if (const int32_t n = outputs.element(i).field("Links").array().num) std::printf("\tout %d:%d", i, n);
        std::printf("\n");
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string command = argc > 3 ? argv[2] : "";
    if (command != "reach" && command != "wires" && command != "fields" && !((command == "places" || command == "open" || command == "press") && argc > 5) &&
        !(command == "drive" && argc > 5) && !((command == "anim" || command == "sequences" || command == "stack" || command == "actions" || command == "widgets" || command == "tabs" || command == "rest" || command == "lists" || command == "providers" || command == "race" || command == "paths" || command == "texts" || command == "rows" || command == "draw" || command == "game" || command == "director" || command == "films" || command == "chapter") &&
          argc > 4)) {
        std::fprintf(stderr, "usage: %s <dir> reach <Package.Scene>...\n"
                             "       %s <dir> places|open <width> <height> <Package.Scene>...\n"
                             "       %s <dir> drive <Package.Scene> <seed> <orders>\n"
                             "       %s <dir> wires <class of operations>...\n", argv[0], argv[0], argv[0], argv[0]);
        return 2;
    }
    Linker linker;
    auto load = [&](const char* name) {
        std::string error;
        auto package = Package::load_file(std::string(argv[1]) + "/" + name + ".upk", &error);
        if (!package) {
            std::fprintf(stderr, "%s: %s\n", name, error.c_str());
            return false;
        }
        linker.add_package(std::move(package));
        return true;
    };
    for (const char* name : kCode)
        if (!load(name)) return 1;
    for (const char* name : kInterface)
        if (!load(name)) return 1;
    for (const char* name : kIfThere)
        if (std::ifstream(std::string(argv[1]) + "/" + name + ".upk").good() && !load(name)) return 1;
    std::string map;
    if (command == "chapter") {  // written to a save and read again, as the console does
        MeProfile profile = default_me_profile(), read;
        std::string error;
        if (!me_chapter_for_id(argv[3], profile.current_chapter) || !ensure_me_save_dir(argv[4], error) ||
            !save_me_profile(argv[4], profile, error) || !load_me_profile(argv[4], read, error))
            return std::fprintf(stderr, "no save of %s %s\n", argv[3], error.c_str()), 1;
        const auto* chapter = campaign::chapter_for_id(me_chapter_id(read.current_chapter));
        if (!chapter) return std::fprintf(stderr, "%s is not in the table of chapters\n", argv[3]), 1;
        map = chapter->persistent;
        if (!load(("maps/" + map).c_str())) return 1;
    }
    linker.link();
    const auto& stats = linker.stats();
    std::fprintf(stderr, "exports %d, unresolved imports %d, scripts %d of %d\n", stats.exports,
                 stats.imports_unresolved, stats.scripts_ok, stats.scripts);
    // <dir>/game holds the Config and Localization folders of the PC game.
    ConfigDb config;
    InstanceStats instances;
    std::string error;
    const char* language = std::getenv("ME_LANGUAGE");
    if (!load_pc_config(std::string(argv[1]) + "/game", language ? language : "FRA", &config, &error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    if (!instantiate_all(linker, &instances, [&] { apply_config(linker, config, config); }) || instances.failures) {
        std::fprintf(stderr, "%s\n", instances.errors.empty() ? "instances" : instances.errors.front().c_str());
        return 1;
    }
    if (command == "reach")
        return reach(linker, config, std::vector<std::string>(argv + 3, argv + argc));
    if (command == "chapter") return chapter_name(linker, config, argv[3], map);
    if (command == "wires") return wires(linker, std::vector<std::string>(argv + 3, argv + argc));
    if (command == "fields") return fields(linker, argv[3], std::vector<std::string>(argv + 4, argv + argc));
    if (command == "drive")
        return drive(linker, argv[3], uint32_t(std::strtoul(argv[4], nullptr, 10)), std::atoi(argv[5]));
    if (command == "stack") return stack(linker, uint32_t(std::strtoul(argv[3], nullptr, 10)), std::atoi(argv[4]));
    if (command == "actions")
        return ui_action_bench(linker, config, uint32_t(std::strtoul(argv[3], nullptr, 10)), std::atoi(argv[4]));
    if (command == "widgets")
        return ui_widget_bench(linker, config, uint32_t(std::strtoul(argv[3], nullptr, 10)), std::atoi(argv[4]));
    if (command == "tabs")
        return ui_tab_bench(linker, config, uint32_t(std::strtoul(argv[3], nullptr, 10)), std::atoi(argv[4]));
    if (command == "rest")
        return ui_rest_bench(linker, config, uint32_t(std::strtoul(argv[3], nullptr, 10)), std::atoi(argv[4]));
    if (command == "race")
        return ui_race_bench(linker, config, uint32_t(std::strtoul(argv[3], nullptr, 10)), std::atoi(argv[4]));
    if (command == "draw") return ui_draw_bench(linker, uint32_t(std::strtoul(argv[3], nullptr, 10)), std::atoi(argv[4]));
    if (command == "game") return ui_game_bench(linker, uint32_t(std::strtoul(argv[3], nullptr, 10)), std::atoi(argv[4]));
    if (command == "films") return film_line_bench(uint32_t(std::strtoul(argv[3], nullptr, 10)), std::atoi(argv[4]));
    if (command == "director") return director_bench(linker, uint32_t(std::strtoul(argv[3], nullptr, 10)), std::atoi(argv[4]));
    if (command == "lists")
        return ui_list_bench(linker, config, uint32_t(std::strtoul(argv[3], nullptr, 10)), std::atoi(argv[4]));
    if (command == "texts")
        return ui_text_store_bench(linker, uint32_t(std::strtoul(argv[3], nullptr, 10)), std::atoi(argv[4]));
    if (command == "rows")
        return ui_row_bench(linker, config, uint32_t(std::strtoul(argv[3], nullptr, 10)), std::atoi(argv[4]));
    if (command == "paths")
        return ui_path_bench(linker, config, uint32_t(std::strtoul(argv[3], nullptr, 10)), std::atoi(argv[4]));
    if (command == "providers")
        return ui_field_bench(linker, config, uint32_t(std::strtoul(argv[3], nullptr, 10)), std::atoi(argv[4]));
    if (command == "sequences")
        return sequences(linker, uint32_t(std::strtoul(argv[3], nullptr, 10)), std::atoi(argv[4]));
    if (command == "anim") return animate(linker, uint32_t(std::strtoul(argv[3], nullptr, 10)), std::atoi(argv[4]));
    if (command == "open")
        return open(linker, config, std::strtof(argv[3], nullptr), std::strtof(argv[4], nullptr),
                    std::vector<std::string>(argv + 5, argv + argc));
    if (command == "press")
        return open(linker, config, std::strtof(argv[3], nullptr), std::strtof(argv[4], nullptr), {argv[5]},
                    std::vector<std::string>(argv + 6, argv + argc));
    return places(linker, std::strtof(argv[3], nullptr), std::strtof(argv[4], nullptr),
                  std::vector<std::string>(argv + 5, argv + argc));
}
