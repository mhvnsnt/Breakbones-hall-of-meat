// What the interface asks about the game around it, the player, the level and the load that is on its way, for
// tools/ui_tree_bench/game.py. The natives are called as a script calls them.

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "core/linker.h"
#include "core/me_world.h"
#include "core/natives_engine.h"
#include "core/ui/base.h"
#include "core/ui/data.h"
#include "host/ui_widget_bench.h"

namespace amr {
namespace {

void hear(Vm& vm, Frame& f, Object*, uint8_t*) {
    const bool accessing = vm.get_bool(f);
    const int type = vm.get_byte(f);
    vm.finish(f);
    std::printf("heard\t%d\t%d\n", int(accessing), type);
}

}  // namespace

int ui_game_bench(Linker& linker, uint32_t seed, int count) {
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    ui::Runtime runtime(world, vm);
    std::string error;
    if (!runtime.bind_layout(&error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    ui::add_base(runtime);
    ui::add_data(runtime);
    MeNativeState state;
    vm.me_state = &state;
    ui::set_save(runtime, nullptr, "");
    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    const auto make = [&](const char* type, const char* name) { return vm.new_object(linker.find_class(type), nullptr, names().make(name)); };
    // The script of the head-up display is replaced by one that only writes down what it is given.
    auto* notify = static_cast<Function*>(linker.find("TdGame.TdHUD.NotifyDiskAccess", "Function"));
    if (!notify) return std::fprintf(stderr, "no NotifyDiskAccess\n"), 1;
    notify->func_flags |= FUNC_Native;
    notify->script.clear();
    if (!vm.register_native("TdGame.TdHUD.NotifyDiskAccess", hear)) return std::fprintf(stderr, "NotifyDiskAccess is not replaced\n"), 1;

    auto* client = runtime.client = make("TdGame.TdGameUISceneClient", "Client");
    auto* scene = vm.new_object(linker.find_class("TdGame.TdUIScene_LoadIndicator"), client, names().make("Scene"));
    auto* widget = vm.new_object(linker.find_class("TdGame.TdUIObject"), scene, names().make("Widget"));
    auto* player = make("Engine.LocalPlayer", "Player");
    auto* controller = make("TdGame.TdPlayerController", "Controller");
    auto* hud = make("TdGame.TdHUD", "HUD");
    auto* level = make("Engine.LevelStreamingKismet", "Level");
    auto* info = linker.find("Engine.Default__WorldInfo");  // the one that every program has
    world.set_object(controller, "myHUD", hud);
    auto* engine = world.game_engine();
    auto* op = make("TdGame.SeqAct_TdLevelCompleted", "Op");
    auto* service = make("Tp.TpUoSystem", "Service");
    auto* saver = make("Ts.TsSystem", "Files");
    const auto who = [&](Object* o) { return !o ? "none" : o == controller ? "controller" : o == info ? "info" : o == service ? "service" : o == saver ? "files" : "other"; };
    const auto asked = [&](const char* what, Object* o, const char* function, const int* index) {
        Object* answer = nullptr;
        const bool ran = world.event_parms(o, function, [&](Function* fn, uint8_t* parms) {
            if (index) std::memcpy(parms + fn->own_props[0]->offset, index, sizeof *index);
        }, [&](Function* fn, const uint8_t* parms) {
            for (auto* p : fn->own_props)
                if (p->prop_flags & CPF_ReturnParm) std::memcpy(&answer, parms + p->offset, sizeof answer);
        });
        std::printf("answer\t%s\t%s\n", what, ran ? who(answer) : "failed");
    };
    for (int n = 0; n < count; ++n) {
        const bool world_there = n >= count / 3;  // the first third has no level
        if (world_there && !world.world_info()) {
            info->flags &= ~uint64_t(RF_ClassDefaultObject);
            if (!world.adopt_levels({info->package->name()}, &error) || world.world_info() != info)
                return std::fprintf(stderr, "no level %s\n", error.c_str()), 1;
            auto& list = *reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(apt::property(info, "StreamingLevels").data));
            array_resize(list, 1, sizeof(Object*));
            std::memcpy(list.data, &level, sizeof level);
        }
        const bool wanted = dice(4) != 0, load = dice(3) == 0, unload = dice(3) == 0, visible = dice(4) != 0;
        world.set_bool(level, "bShouldBeLoaded", wanted);
        world.set_bool(level, "bHasLoadRequestPending", load);
        world.set_bool(level, "bHasUnloadRequestPending", unload);
        world.set_bool(level, "bIsVisible", visible);
        const bool is_loading = dice(4) != 0, has_controller = dice(4) != 0, has_actor = dice(4) != 0, has_player = dice(4) != 0;
        world.set_bool(scene, "bIsLoadingLevel", is_loading);
        world.set_object(scene, "PlayerController", has_controller ? controller : nullptr);
        world.set_object(player, "Actor", has_actor ? controller : nullptr);
        world.set_object(scene, "PlayerOwner", has_player ? player : nullptr);
        runtime.impl().player = has_player ? player : nullptr;
        const int index = int(dice(4)) - 2;
        std::printf("round\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\n", int(world_there), int(wanted), int(load), int(unload), int(visible),
                    int(is_loading), int(has_controller), int(has_actor), int(has_player), index);
        me_tick_load_indicator(world, scene);
        std::printf("ticked\n");
        asked("scene player", scene, "GetTdPlayerController", &index);
        const int first = index > 0 ? 0 : index;  // the PC reads beside its list for a widget and a player that is not there
        asked("widget player", widget, "GetTdPlayerController", &first);
        asked("scene level", scene, "GetWorldInfo", nullptr);
        asked("widget level", widget, "GetWorldInfo", nullptr);
        asked("operation level", op, "GetWorldInfo", nullptr);
        asked("engine level", engine, "GetCurrentWorldInfo", nullptr);
        const bool serves = dice(2) != 0, holds = dice(2) != 0;
        std::printf("services\t%d\t%d\n", int(serves), int(holds));
        world.set_object(engine, "OnlineSubsystem", serves ? service : nullptr);
        asked("service", engine, "GetOnlineSubsystem", nullptr);
        world.event_parms(saver, "SetTsSystem", [&](Function* fn, uint8_t* parms) {
            auto* given = holds ? saver : nullptr;
            std::memcpy(parms + fn->own_props[0]->offset, &given, sizeof given);
        }, [](Function*, const uint8_t*) {});
        asked("files", saver, "GetTsSystem", nullptr);
        const bool moved = dice(2) != 0, inside = dice(4) != 0;
        world.set_bool(scene, "bUpdateScenePositions", moved);
        world.set_bool(scene, "bRefreshStringFormatting", false);
        world.set_object(widget, "OwnerScene", inside ? scene : nullptr);
        world.event(widget, "RequestFormattingUpdate");
        std::printf("marks\t%d\t%d\t%d\t%d\n", int(moved), int(inside), int(ui::faces_resolved(runtime, scene, ui::Left)),
                    int(world.get_bool(scene, "bRefreshStringFormatting")));
    }
    const char* const files[] = {"edge_p", "SP-Edge-p", "-", "Tutorial_p", "x-", "-y"};
    const char* const titles[] = {"", "A title", "-", "a-b"};
    for (const char* file : files)
        for (const char* title : titles)
            for (const bool prefix : {false, true})
                std::printf("map\t'%s\t'%s\t%d\t'%s\n", file, title, int(prefix), me_map_name(file, title, prefix).c_str());
    // The script variables that take the widgets of their names: every class of scene and of widget of the game.
    const auto below = [](const Class* type, const Class* above) {
        while (type && type != above) type = type->super_class();
        return type != nullptr;
    };
    const auto chain = [](const Class* type) {
        std::string out;
        for (; type; type = type->super_class()) out += (out.empty() ? "" : ",") + names().str(type->name);
        return out;
    };
    const auto put_children = [&](Object* o, const std::vector<Object*>& all) {
        auto& list = *reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(apt::property(o, "Children").data));
        array_resize(list, int32_t(all.size()), sizeof(Object*));
        if (!all.empty()) std::memcpy(list.data, all.data(), all.size() * sizeof(Object*));
    };
    auto *scenes = linker.find_class("TdGame.TdUIScene"), *widgets = linker.find_class("TdGame.TdUIObject"), *label = linker.find_class("Engine.UILabel");
    // 0x0129d680 also puts below a widget the ones that its own fields hold. In the packages they are there already: the
    // widgets of the game's pages, how many such fields, and those whose widget is not below.
    for (auto* object : linker.objects()) {
        if (!object || object->kind != ObjKind::Object || !object->props || !object->is_a(widgets) || object->path().find("Default__") != std::string::npos) continue;
        int there = 0, missing = 0;
        const auto list = apt::property(object, "Children").array();
        for (const auto* p : object->cls->all_props)
            if (p->pk == PropKind::Object && !(p->prop_flags & CPF_Transient) && (p->prop_flags & 0x4400008) == 0x4400008)
                for (int32_t i = 0; i < std::max(1, p->array_dim); ++i)
                    if (auto* held = reinterpret_cast<Object**>(object->props + p->offset)[i]; held && apt::is_a(held, "UIObject")) {
                        auto** first = static_cast<Object**>(list.data);
                        const bool below_it = std::find(first, first + list.num, held) != first + list.num;
                        ++(below_it ? there : missing);
                        if (!below_it) {
                            auto *owner = world.get_object(held, "Owner"), *place = world.get_object(held, "OwnerScene");
                            std::printf("apart\t%s\t%s\t%s\t%s\n", names().str(p->name).c_str(), names().str(world.get_name(held, "WidgetTag")).c_str(),
                                        owner ? owner->path().c_str() : "none", place ? place->path().c_str() : "none");
                        }
                    }
        if (there || missing) std::printf("kept\t%s\t%s\t%d\t%d\n", names().str(object->cls->name).c_str(), object->path().c_str(), there, missing);
    }
    for (auto* object : linker.objects()) {
        if (!object || object->kind != ObjKind::Class) continue;
        auto* type = static_cast<Class*>(object);
        if (!below(type, scenes) && !below(type, widgets)) continue;
        std::vector<const Property*> held;
        for (const auto* p : type->all_props)
            if (p->pk == PropKind::Object && p->ref && p->ref->kind == ObjKind::Class) held.push_back(p);
        for (int again = 0; again < 2; ++again) {
            std::vector<Object*> things = {nullptr};
            auto* o = vm.new_object(type, nullptr, names().make("Taker"));
            things.push_back(o);
            const bool deep = below(type, scenes) && dice(2);
            std::printf("taker\t%s\t%d\t%s\n", below(type, scenes) ? "UTdUIScene" : "UTdUIObject", int(deep), names().str(type->name).c_str());
            std::vector<Object*> first, second;
            for (const auto* p : held) {
                std::printf("holds\t%s\t%llu\t%d\t%s\n", names().str(p->name).c_str(), static_cast<unsigned long long>(p->prop_flags),
                            p->array_dim, chain(static_cast<Class*>(p->ref)).c_str());
                std::memset(o->props + p->offset, 0, size_t(p->size()));
                auto* wanted = static_cast<Class*>(p->ref);
                const uint32_t place = dice(6);  // most of them are there, some deeper, some of another class
                if (place == 0 || !below(wanted, linker.find_class("Engine.UIObject"))) continue;
                auto* child = vm.new_object(dice(5) ? wanted : label, nullptr, names().make("Taken"));
                world.set_name(child, "WidgetTag", p->name);
                put_children(child, {});
                things.push_back(child);
                (place < 5 || first.empty() ? first : second).push_back(child);
                if (dice(8) == 0 || ((p->prop_flags & 0x4400008) == 0x4400008 && dice(4)))
                    std::memcpy(o->props + p->offset, &things[2 + dice(uint32_t(things.size()) - 2)], sizeof(Object*));
            }
            put_children(o, first);
            if (!first.empty()) put_children(first[0], second);
            const auto id = [&](const Object* one) {
                for (size_t i = 0; i < things.size(); ++i)
                    if (things[i] == one) return int(i);
                return -1;
            };
            const auto state = [&](const char* word) {
                std::printf("%s", word);
                for (const auto* p : held)
                    for (int32_t i = 0; i < std::max(1, p->array_dim); ++i) std::printf("\t%d", id(reinterpret_cast<Object**>(o->props + p->offset)[i]));
                std::printf("\n");
            };
            for (auto* list : {&first, &second})
                for (auto* child : *list)
                    std::printf("child\t%d\t%d\t%s\t%s\n", id(child), list == &first ? 1 : id(first[0]),
                                names().str(world.get_name(child, "WidgetTag")).c_str(), chain(static_cast<Class*>(child->cls)).c_str());
            state("before");
            ui::take_children(runtime, o, deep);
            state("took");
            std::printf("below");
            const auto now = apt::property(o, "Children").array();
            for (int32_t i = 0; i < now.num; ++i) std::printf("\t%d", id(static_cast<Object**>(now.data)[i]));
            std::printf("\n");
        }
    }
    return 0;
}

}  // namespace amr
