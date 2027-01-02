#include <cstdio>
#include <cstring>
#include <map>

#include "core/config.h"
#include "core/linker.h"
#include "core/ui/base.h"
#include "core/ui/widget_objects.h"
#include "host/ui_widget_bench.h"

namespace amr {
namespace {

std::map<const Object*, std::string> name;
bool quiet = true;

uint32_t bits(float v) {
    uint32_t n;
    std::memcpy(&n, &v, sizeof n);
    return n;
}
void say(const Object* o, const std::string& what) {
    if (!quiet) std::printf("call\t%s %s\n", name.count(o) ? name[o].c_str() : "?", what.c_str());
}

// What a super class would do. The bench of the tree proves those.
struct Above {
    static void initialize(ui::Runtime&, Object* o, Object*, Object*) { say(o, "above initialize"); }
    static bool docking(ui::Runtime&, Object* o, std::vector<ui::DockingNode>&, ui::Face face) {
        return say(o, "node " + std::to_string(face)), true;
    }
    static void resolve(ui::Runtime&, Object* o, ui::Face face) { say(o, "above resolve " + std::to_string(face)); }
    static void resolution(ui::Runtime&, Object* o, const float*, const float*) { say(o, "above resolution"); }
    static void names(ui::Runtime&, Object* o, std::vector<Name>& out) {
        say(o, "above names"), out.push_back(names_of_above());
    }
    static Name names_of_above() { return amr::names().make("FromAbove"); }
    static bool key(ui::Runtime&, Object* o, const ui::InputEvent&) { return say(o, "above key"), true; }
};

}  // namespace

int ui_tab_bench(Linker& linker, const ConfigDb& config, uint32_t seed, int count) {
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    world.set_game_config(config);
    ui::Runtime runtime(world, vm);
    std::string error;
    if (!runtime.bind_layout(&error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    ui::add_base(runtime);
    ui::add_widgets(runtime);
    ui::WidgetOps above;
    above.initialize = Above::initialize;
    above.add_docking_node = Above::docking;
    above.resolve_face = Above::resolve;
    above.resolution_changed = Above::resolution;
    above.action_names = Above::names;
    for (const char* path : {"Engine.UIObject", "Engine.UILabelButton"}) ui::widget_class(runtime, path, above);
    ui::WidgetOps key;
    key.input_key = Above::key;
    ui::widget_class(runtime, "Engine.UIButton", key);
    runtime.impl().probe = [&](Object* o, const std::string& what, bool*) { return say(o, what), !quiet || name.count(o); };

    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    const auto made = [&](const char* path, const std::string& called, Object* outer = nullptr) {
        auto* o = vm.new_object(linker.find_class(path), outer, names().make(called));
        name[o] = called;
        return o;
    };
    const auto list = [](Object* o, const char* field, const std::vector<Object*>& items) {
        auto& to = *reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(apt::property(o, field).data));
        array_resize(to, int32_t(items.size()), sizeof(Object*));
        std::copy(items.begin(), items.end(), static_cast<Object**>(to.data));
    };
    const auto real = [](Object* o, const char* field, int32_t i, const char* member, float value) {
        auto at = apt::property(o, field);
        at.data += i * at.property->elem_size;
        std::memcpy(const_cast<uint8_t*>(at.field(member).data), &value, sizeof value);
    };
    static const char* const kOwners[] = {"Engine.UITabControl", "Engine.UIPanel", "TdGame.TdUITabControl"};

    for (int n = 0; n < count; ++n) {
        quiet = true, name.clear();
        std::printf("round\n");
        auto* scene = made("Engine.UIScene", "Scene");
        auto* control = made("TdGame.TdUITabControl", "Control");
        world.set_bool(control, "bAllowPagePreviews", false);
        const auto own = [&](Object* o, Object* owner) {
            world.set_object(o, "OwnerScene", scene);
            world.set_object(o, "Owner", owner);
            std::memset(&ui::dock_of(runtime, o), 0, sizeof(ui::DockingSet));
            ui::dock_of(runtime, o).owner = o;
            std::memset(ui::dock_of(runtime, o).target_face, ui::FaceCount, ui::FaceCount);
        };
        own(control, nullptr);
        const uint32_t what = dice(12);
        const uint32_t pages = dice(5), side = dice(what < 2 ? 5 : 4);
        std::vector<Object*> page, button;
        std::string line;
        for (uint32_t i = 0; i < pages; ++i) {
            const bool there = what < 7 || dice(5) != 0;  // the PC wants every button for the layout
            button.push_back(there ? made("TdGame.TdUITabButton", "Button" + std::to_string(i)) : nullptr);
            page.push_back(made("TdGame.TdUITabPage", "Page" + std::to_string(i)));
            if (there) {
                ui::own_components(runtime, button[i]);
                own(button[i], control);
                const bool text = dice(5) != 0;
                auto* part = text ? made("Engine.UIComp_DrawString", "Text" + std::to_string(i), button[i]) : nullptr;
                world.set_object(button[i], "StringRenderComponent", part);
                line += text ? "\t2" : "\t1";
            } else line += "\t0";
            own(page[i], button[i]);
            world.set_object(page[i], "TabButton", button[i]);
        }
        list(control, "Pages", page);
        world.set_byte(control, "TabDockFace", uint8_t(side));
        world.set_byte(control, "TabSizeMode", 1);
        const bool update = dice(3) != 0;
        world.set_bool(control, "bUpdateLayout", update);
        const float edges[4] = {float(dice(900)) / 7.f, float(dice(500)) / 7.f, 200.f + float(dice(9000)) / 9.f, 100.f + float(dice(5000)) / 9.f};
        const uint32_t resolved = dice(3) ? 15 : dice(16);
        auto& position = ui::position_of(runtime, control);
        std::memset(&position, 0, sizeof position);
        for (int face = 0; face < 4; ++face) {
            position.value[face] = ui::bounds_of(runtime, control)[face] = edges[face];
            position.scale[face] = ui::Scale::PixelViewport;
            ui::dock_of(runtime, control).resolved[face] = uint8_t(resolved >> face & 1);
        }
        const float size = float(1 + dice(90)) / 13.f, padding = float(dice(4) ? dice(90) : 0) / 13.f - 1.f;
        const uint32_t scales[2] = {dice(2), dice(2)}, down[2] = {dice(2), dice(2)};
        real(control, "TabButtonSize", 0, "Value", size), real(control, "TabButtonPadding", 1, "Value", padding);
        for (int i = 0; i < 2; ++i) {
            auto at = apt::property(control, i ? "TabButtonPadding" : "TabButtonSize");
            at.data += i * at.property->elem_size;
            *const_cast<uint8_t*>(at.field("ScaleType").data) = uint8_t(scales[i]);
            *const_cast<uint8_t*>(at.field("Orientation").data) = uint8_t(down[i]);
        }
        std::printf("control\t%u\t%d\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\n", side, int(update), bits(edges[0]), bits(edges[1]), bits(edges[2]),
                    bits(edges[3]), resolved, bits(size), scales[0], down[0], bits(padding), scales[1], down[1]);
        std::printf("pages%s\n", line.c_str());

        const auto& ops = runtime.ops(control);
        const auto face = ui::Face(dice(4));
        const auto run = [&](const char* order, int a = 0, int b = 0, const std::string& more = "") {
            std::printf("run\t%s\t%d\t%d\t%s\n", order, a, b, more.c_str());
            quiet = false;
        };
        const auto id = [&](Object* o) { return o ? name[o] : std::string("None"); };
        if (what < 3) {
            run("links"), ops.before_docking(runtime, control);
            quiet = true;
            std::printf("flag\t%d\n", int(world.get_bool(control, "bUpdateLayout")));
        } else if (what == 3 && dice(2)) {
            for (const auto* flag : {"bUpdateDockingStack", "bUpdateScenePositions", "bUpdateNavigationLinks", "bRefreshWidgetStyles", "bRefreshStringFormatting"})
                world.set_bool(scene, flag, false);
            run("ask"), vm.call(control, linker.find_function(control->cls, names().make("RequestLayoutUpdate")), nullptr);
            quiet = true;
            std::printf("flag\t%d\n", int(world.get_bool(control, "bUpdateLayout")));
            std::printf("scene\t%d\t%d\t%d\t%d\t%d\n", int(world.get_bool(scene, "bUpdateDockingStack")), int(world.get_bool(scene, "bUpdateScenePositions")),
                        int(world.get_bool(scene, "bUpdateNavigationLinks")), int(world.get_bool(scene, "bRefreshWidgetStyles")),
                        int(world.get_bool(scene, "bRefreshStringFormatting")));
        } else if (what == 3) {
            const float before[2] = {1280, 720}, now[2] = {960, 544};
            run("resolution"), ops.resolution_changed(runtime, control, before, now);
            quiet = true;
            std::printf("flag\t%d\n", int(world.get_bool(control, "bUpdateLayout")));
        } else if (what == 4) {
            std::vector<ui::DockingNode> stack;
            for (uint32_t i = dice(4); i--;) stack.push_back({dice(3) ? control : scene, uint8_t(dice(4))});
            std::string held;
            for (const auto& node : stack) held += (node.widget == control ? "Control" : "Scene") + std::string(" ") + std::to_string(node.face) + " ";
            run("node", face, 0, held), ops.add_docking_node(runtime, control, stack, face);
        } else if (what == 5 || what == 6) {
            for (auto* o : button)
                if (o) std::memset(ui::bounds_of(runtime, o), 0, 4 * sizeof(float));
            run("resolve", face), ops.resolve_face(runtime, control, face);
            quiet = true;
            for (auto* o : button)
                if (o) {
                    const float* at = ui::bounds_of(runtime, o);
                    std::printf("bounds\t%s\t%u\t%u\t%u\t%u\n", name[o].c_str(), bits(at[0]), bits(at[1]), bits(at[2]), bits(at[3]));
                }
        } else if (what == 7 || what == 8) {
            // The way of the focus is in the bench of the tree, amr_me_ui drive.
            if (what == 7) {
                run("start"), ops.initialize(runtime, control, scene, dice(2) ? scene : nullptr);
            } else {
                std::vector<Name> held;
                std::string first;
                for (uint32_t i = dice(3); i--;) held.push_back(names().make("Held" + std::to_string(i))), first += names().str(held.back()) + std::string(" ");
                run("names", int(held.size()), 0, first), ops.action_names(runtime, control, held);
                quiet = true;
                std::printf("names");
                for (const auto& one : held) std::printf("\t%s", names().str(one).c_str());
                std::printf("\n");
            }
        } else if (what == 9) {
            const bool own_kind = dice(2) != 0;
            auto* one = made(own_kind ? "TdGame.TdUITabButton" : "Engine.UITabButton", "One");
            const uint32_t owner = dice(3), key = dice(3);
            own(one, owner ? control : made("Engine.UIPanel", "Panel"));
            static const char* const kKeys[] = {"Clicked", "NextControl", "clicked"};
            ui::InputEvent input;
            input.alias = names().make(kKeys[key]);
            run("key", int(owner != 0), int(own_kind), kKeys[key]);
            const bool used = runtime.ops(one).input_key(runtime, one, input);
            quiet = true;
            std::printf("answer\t%d\n", int(used));
        } else if (what == 10) {
            auto* one = made("TdGame.TdUITabPage", "One");
            auto* before = made("TdGame.TdUITabButton", "Before");
            own(one, nullptr);
            world.set_object(one, "TabButton", before);
            std::vector<Object*> kids, all;
            std::string bound;
            const uint32_t size = dice(5);
            for (uint32_t i = 0; i < size; ++i) {
                all.push_back(made("Engine.UIPanel", "Kid" + std::to_string(i)));
                own(all[i], one);
                const uint32_t deep = i ? dice(i + 1) : 0;  // 0: a child of the page
                if (!deep) kids.push_back(all[i]);
                auto& delegate = *reinterpret_cast<ScriptDelegate*>(const_cast<uint8_t*>(apt::property(all[i], "__NotifyPositionChanged__Delegate").data));
                const uint32_t target = dice(3), function = dice(4);
                static const char* const kFunctions[] = {"OnChildRepositioned", "OnChildRepositioned", "Other", "None"};
                delegate.object = target == 0 ? nullptr : target == 1 ? one : control;
                delegate.function = function == 3 ? Name{} : names().make(kFunctions[function]);
                bound += std::to_string(deep) + " " + std::to_string(target) + " " + kFunctions[function] + " ";
                if (deep) {
                    std::vector<Object*> mine;
                    const auto& held = ui::children_of(runtime, all[deep - 1]);
                    for (int32_t k = 0; k < held.num; ++k) mine.push_back(ui::child_of(runtime, all[deep - 1], k));
                    mine.push_back(all[i]);
                    list(all[deep - 1], "Children", mine);
                }
            }
            list(one, "Children", kids);
            const uint32_t owner = dice(3);
            Object* owners[] = {nullptr, made("TdGame.TdUITabButton", "Owner"), made("Engine.UIPanel", "Panel")};
            run("page", int(owner), int(size), bound), runtime.ops(one).initialize(runtime, one, scene, owners[owner]);
            quiet = true;
            std::printf("button\t%s\n", id(world.get_object(one, "TabButton")).c_str());
            std::printf("bound");
            for (auto* o : all) {
                const auto& delegate = *reinterpret_cast<const ScriptDelegate*>(apt::property(o, "__NotifyPositionChanged__Delegate").data);
                std::printf("\t%s\t%s", id(delegate.object).c_str(), names().str(delegate.function).c_str());
            }
            std::printf("\n");
        } else {
            // Who holds the page, and may its button open it.
            std::vector<Object*> chain[2];
            std::string kinds;
            auto* one = made("TdGame.TdUITabPage", "One");
            auto* key_one = made("TdGame.TdUITabButton", "OneButton");
            own(one, nullptr), own(key_one, nullptr);
            for (int c = 0; c < 2; ++c) {
                auto* below = c ? key_one : one;
                for (uint32_t i = dice(3); i--;) {
                    const uint32_t type = dice(3);
                    auto* o = made(kOwners[type], (c ? "B" : "A") + std::to_string(chain[c].size()));
                    own(o, nullptr);
                    world.set_object(below, "Owner", o), below = o;
                    chain[c].push_back(o);
                    kinds += std::to_string(c) + " " + std::to_string(type) + " ";
                }
            }
            const uint32_t link = dice(3);  // no button, a button elsewhere, the button that holds the page
            world.set_object(one, "TabButton", link ? key_one : nullptr);
            if (link == 2) world.set_object(one, "Owner", key_one);
            bool result = false;
            run("holder", int(link), 0, kinds);
            Object* found = nullptr;
            const auto ask = [&](Object* o, const char* function) {
                world.event_parms(o, function, [](Function*, uint8_t*) {}, [&](Function* fn, const uint8_t* parms) {
                    std::memcpy(&found, parms + fn->return_prop->offset, sizeof found);
                });
            };
            ask(one, "GetOwnerTabControl");
            quiet = true;
            std::printf("from\t%s\n", id(found).c_str());

            const bool on = dice(3) != 0, owner_on = dice(3) != 0, holds = dice(4) != 0;
            const auto state = [&](Object* o, bool enabled) {
                auto* s = made(enabled ? "Engine.UIState_Enabled" : "Engine.UIState_Disabled", "State", o);
                *const_cast<uint8_t*>(apt::property(s, "PlayerIndexMask").data) = 1;
                return s;
            };
            auto* mine = state(key_one, on);
            const bool targeted = dice(2);
            list(key_one, "StateStack", {mine});
            if (targeted) {
                auto* s = made("Engine.UIState_TargetedTab", "State", key_one);
                *const_cast<uint8_t*>(apt::property(s, "PlayerIndexMask").data) = 1;
                list(key_one, "StateStack", {mine, s});
            }
            own(key_one, control);
            list(control, "StateStack", {state(control, owner_on)});
            world.set_object(key_one, "TabPage", holds ? one : nullptr);
            list(scene, "StateStack", {state(scene, true)});
            run("may", on | owner_on << 1 | holds << 2 | targeted << 3);
            world.event_parms(key_one, "CanActivateButton", [](Function*, uint8_t*) {}, [&](Function* fn, const uint8_t* parms) {
                result = bool_get(fn->return_prop, parms + fn->return_prop->offset);
            });
            quiet = true;
            std::printf("answer\t%d\n", int(result));
            world.set_object(one, "TabButton", key_one);
            std::vector<Object*> two = page;
            two.push_back(one);
            list(control, "Pages", two);
            run("targeted");
            found = nullptr, ask(control, "FindTargetedTab");
            quiet = true;
            std::printf("from\t%s\n", id(found).c_str());
        }
        std::printf("done\n");
    }
    return 0;
}

}  // namespace amr
