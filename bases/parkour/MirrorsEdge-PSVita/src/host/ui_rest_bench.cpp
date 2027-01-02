// The small functions that the other benches leave out: a scroll bar and its three parts, the styles that a tab control gives
// to its buttons, the docks of a list, and what a widget or a store tells its scripts. For tools/ui_tree_bench/rest.py.
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "core/linker.h"
#include "core/ui/base.h"
#include "core/ui/data.h"
#include "core/ui/widget_objects.h"
#include "host/ui_widget_bench.h"

namespace amr {
namespace {

std::map<const Object*, std::string> name;
bool quiet = true;
std::map<const Object*, int> answers;  // of the widgets that something is docked to

std::string id(const Object* o) { return !o ? "None" : name.count(o) ? name[o] : "?"; }
uint32_t bits(float v) {
    uint32_t n;
    v += 0.f;  // no minus on a zero
    std::memcpy(&n, &v, sizeof n);
    return n;
}
void say(const std::string& what) {
    if (!quiet) std::printf("call\t%s\n", what.c_str());
}

struct Above {
    static void initialize(ui::Runtime&, Object* o, Object* scene, Object* owner) {
        say(id(o) + " above initialize " + id(scene) + " " + id(owner));
    }
    static void pre_render(ui::Runtime&, Object* o) { say(id(o) + " above pre render"); }
    static bool docking(ui::Runtime&, Object* o, std::vector<ui::DockingNode>& stack, ui::Face face) {
        say(id(o) + " node " + std::to_string(face) + " " + std::to_string(stack.size()));
        return answers[o] != 0;
    }
};

template <const char* const& What>
void hear(Vm& vm, Frame& f, Object* self, uint8_t*) {
    auto* player = vm.get_object(f);
    vm.finish(f);
    say(id(self) + " " + What + " " + id(player));
}
const char* const kRegistered = "Registered";
const char* const kUnregistered = "Unregistered";

}  // namespace

int ui_rest_bench(Linker& linker, const ConfigDb& config, uint32_t seed, int count) {
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    world.set_game_config(config);
    ui::Runtime runtime(world, vm);
    std::string error;
    if (!runtime.bind_layout(&error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    ui::add_base(runtime);
    ui::add_widgets(runtime);
    ui::add_data(runtime);
    ui::WidgetOps above;
    above.initialize = Above::initialize;
    above.pre_render = Above::pre_render;
    ui::widget_class(runtime, "Engine.UIObject", above);
    ui::WidgetOps target;
    target.add_docking_node = Above::docking;
    ui::widget_class(runtime, "Engine.UIPanel", target);
    runtime.impl().probe = [&](Object* o, const std::string& what, bool*) {
        std::string line = id(o) + " " + what;
        if (what == "AddedChild")
            for (const auto& arg : *runtime.impl().given) line += " " + id(arg.object);
        return say(line), true;
    };
    // The scripts of a store are replaced by ones that only write down what they are given.
    for (const auto& [path, fn] : {std::pair{"Engine.UIDataStore.Registered", &hear<kRegistered>},
                                   std::pair{"Engine.UIDataStore.Unregistered", &hear<kUnregistered>}}) {
        auto* event = static_cast<Function*>(linker.find(path, "Function"));
        if (!event) return std::fprintf(stderr, "no %s\n", path), 1;
        event->func_flags |= FUNC_Native;
        event->script.clear();
        if (!vm.register_native(path, fn)) return std::fprintf(stderr, "%s is not replaced\n", path), 1;
    }

    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    const auto made = [&](const char* path, const std::string& called, Object* outer = nullptr) {
        auto* o = vm.new_object(linker.find_class(path), outer, names().make(called));
        name[o] = called;
        return o;
    };
    const auto bytes = [](Object* o, const char* field) { return const_cast<uint8_t*>(apt::property(o, field).data); };
    // A style that nobody else has: its number is in the 16 bytes that name it.
    const auto mark = [&](Object* o, const char* field, uint32_t number) {
        auto* at = const_cast<uint8_t*>(apt::property(o, field).field("AssignedStyleID").data);
        const uint32_t word[4] = {number, number + 7, 3, 4};
        std::memcpy(at, word, sizeof word);
    };
    const auto marked = [&](Object* o, const char* field) {
        uint32_t number;
        std::memcpy(&number, apt::property(o, field).field("AssignedStyleID").data, sizeof number);
        return number;
    };
    uint32_t styles = 1000;

    for (int n = 0; n < count; ++n) {
        quiet = true, name.clear(), answers.clear();
        auto* scene = made("Engine.UIScene", "Scene");
        const auto own = [&](Object* o, Object* owner) {
            world.set_object(o, "OwnerScene", scene);
            world.set_object(o, "Owner", owner);
            auto& dock = ui::dock_of(runtime, o);
            std::memset(&dock, 0, sizeof dock);
            dock.owner = o;
            std::memset(dock.target_face, ui::FaceCount, ui::FaceCount);
            return o;
        };
        const auto random_dock = [&](Object* o, const std::vector<Object*>& to) {
            auto& dock = ui::dock_of(runtime, o);
            std::string line = "dock\t" + id(o);
            for (int face = 0; face < 4; ++face) {
                auto* other = to[dice(uint32_t(to.size()))];
                dock.target[face] = other;
                dock.target_face[face] = other ? uint8_t(dice(4)) : uint8_t(ui::FaceCount);
                dock.padding[face] = float(int(dice(40)) - 20) / 4.f;
                dock.linking[face] = 0;
                line += "\t" + id(other) + "\t" + std::to_string(dock.target_face[face]) + "\t" + std::to_string(bits(dock.padding[face]));
            }
            std::printf("%s\n", line.c_str());
        };
        const auto show_dock = [&](Object* o) {
            const auto& dock = ui::dock_of(runtime, o);
            std::printf("docked\t%s", id(o).c_str());
            for (int face = 0; face < 4; ++face)
                std::printf("\t%s\t%d\t%u", id(dock.target[face]).c_str(), int(dock.target_face[face]), bits(dock.padding[face]));
            std::printf("\n");
        };
        const uint32_t what = dice(7);
        std::printf("round\t%u\n", what);

        if (what < 2) {
            // The bar of a list: it starts, then it is about to be drawn.
            auto* list = own(made("Engine.UIList", "List"), nullptr);
            auto* bar = own(made("Engine.UIScrollbar", "Bar"), list);
            static const char* const kParts[][3] = {{"IncrementButton", "IncrementStyle", "Engine.UIScrollbarButton"},
                                                    {"DecrementButton", "DecrementStyle", "Engine.UIScrollbarButton"},
                                                    {"MarkerButton", "MarkerStyle", "Engine.UIScrollbarMarkerButton"}};
            std::vector<Object*> image, part;
            for (const auto& row : kParts) {
                part.push_back(own(made(row[2], row[0]), bar));
                world.set_object(bar, row[0], part.back());
                image.push_back(made("Engine.UIComp_DrawImage", std::string(row[0]) + "Image", part.back()));
                world.set_object(part.back(), "BackgroundImageComponent", image.back());
                mark(bar, row[1], ++styles);
            }
            const float wide = float(dice(200)) / 8.f, tall = float(dice(200)) / 8.f;
            std::memcpy(bytes(bar, "BarWidth"), &wide, sizeof wide);
            std::memcpy(bytes(bar, "ButtonsExtent"), &tall, sizeof tall);
            const bool corner = dice(2) != 0;
            world.set_bool(bar, "bAddCornerPadding", corner);
            std::printf("bar\t%u\t%u\t%d\n", bits(wide), bits(tall), int(corner));
            random_dock(bar, {nullptr, list});
            random_dock(part[0], {nullptr, bar});
            random_dock(part[1], {nullptr, bar});
            const auto& ops = runtime.ops(bar);
            auto* owner = dice(2) ? list : nullptr;
            std::printf("run\tstart\t%s\n", id(owner).c_str());
            quiet = false, ops.initialize(runtime, bar, scene, owner), quiet = true;
            static const char* const kStyles[] = {"IncrementStyle", "DecrementStyle", "MarkerStyle", "WidgetStyle"};
            for (const char* style : kStyles) {
                std::printf("run\tstyle\tBar\t%s\n", style);
                for (size_t i = 0; i < part.size(); ++i)
                    if (std::strcmp(style, "WidgetStyle") && marked(image[i], "ImageStyle") == marked(bar, style))
                        std::printf("call\t%s takes %s\n", id(part[i]).c_str(), style);
            }
            std::printf("run\tbefore\n");
            quiet = false, ops.pre_render(runtime, bar), quiet = true;
            for (auto* o : {bar, part[0], part[1]}) show_dock(o);
        } else if (what == 2) {
            // The two styles of a tab control go to the button of each page.
            auto* control = own(made("TdGame.TdUITabControl", "Control"), nullptr);
            const uint32_t pages = dice(5);
            std::vector<Object*> page, button, image, text;
            std::string line;
            for (uint32_t i = 0; i < pages; ++i) {
                const std::string digit = std::to_string(i);
                page.push_back(own(made("TdGame.TdUITabPage", "Page" + digit), control));
                button.push_back(dice(5) ? own(made("TdGame.TdUITabButton", "Button" + digit), control) : nullptr);
                image.push_back(nullptr), text.push_back(nullptr);
                line += button[i] ? "\t1" : "\t0";
                world.set_object(page[i], "TabButton", button[i]);
                if (!button[i]) continue;
                image[i] = made("Engine.UIComp_DrawImage", "Image" + digit, button[i]);
                text[i] = made("Engine.UIComp_DrawString", "Text" + digit, button[i]);
                world.set_object(button[i], "BackgroundImageComponent", image[i]);
                world.set_object(button[i], "StringRenderComponent", text[i]);
                world.set_name(image[i], "StyleResolverTag", names().make("TabButtonBackgroundStyle"));
                world.set_name(text[i], "StyleResolverTag", names().make("TabButtonCaptionStyle"));
            }
            auto& list = *reinterpret_cast<ScriptArray*>(bytes(control, "Pages"));
            array_resize(list, int32_t(pages), sizeof(Object*));
            std::copy(page.begin(), page.end(), static_cast<Object**>(list.data));
            mark(control, "TabButtonBackgroundStyle", ++styles), mark(control, "TabButtonCaptionStyle", ++styles);
            std::printf("pages%s\n", line.c_str());
            runtime.ops(control).initialize(runtime, control, scene, nullptr);
            for (const char* style : {"TabButtonBackgroundStyle", "TabButtonCaptionStyle", "WidgetStyle"}) {
                std::printf("run\tstyle\tControl\t%s\n", style);
                for (uint32_t i = 0; i < pages; ++i) {
                    const bool back = !std::strcmp(style, "TabButtonBackgroundStyle"), front = !std::strcmp(style, "TabButtonCaptionStyle");
                    if (button[i] && ((back && marked(image[i], "ImageStyle") == marked(control, style)) ||
                                      (front && marked(text[i], "StringStyle") == marked(control, style))))
                        std::printf("call\t%s takes %s\n", id(button[i]).c_str(), style);
                }
            }
        } else if (what < 5) {
            // One face of a list goes on the stack after the faces that it needs.
            auto* list = own(made("Engine.UIList", "List"), nullptr);
            auto* panel = own(made("Engine.UIPanel", "Panel"), nullptr);
            auto* other = own(made("Engine.UIPanel", "Other"), nullptr);
            const bool component = dice(3) != 0;
            world.set_object(list, "CellDataComponent", component ? made("Engine.UIComp_ListPresenter", "Cells", list) : nullptr);
            answers[panel] = int(dice(4) != 0), answers[other] = int(dice(4) != 0);
            std::printf("list\t%d\t%d\t%d\n", int(component), answers[panel], answers[other]);
            random_dock(list, {nullptr, nullptr, nullptr, panel, other});
            auto& dock = ui::dock_of(runtime, list);
            // The program docks a face to its own widget when the target is the scene.
            std::string self = "self";
            for (int face = 0; face < 4; ++face) {
                const bool scene_target = !dock.target[face] && dice(4) == 0;
                if (scene_target) dock.target[face] = list, dock.target_face[face] = uint8_t(dice(4));
                self += "\t" + std::to_string(int(scene_target)) + "\t" + std::to_string(dock.target_face[face]);
                dock.linking[face] = uint8_t(dice(6) == 0);
                self += "\t" + std::to_string(dock.linking[face]);
            }
            std::printf("%s\n", self.c_str());
            std::vector<ui::DockingNode> stack;
            std::string held;
            for (uint32_t i = dice(4); i--;) stack.push_back({dice(2) ? list : panel, uint8_t(dice(4))});
            const auto text = [&] {
                std::string out;
                for (const auto& node : stack) out += "\t" + id(node.widget) + "\t" + std::to_string(node.face);
                return out;
            };
            const auto face = ui::Face(dice(4));
            std::printf("run\tnode\t%d%s\n", int(face), text().c_str());
            quiet = false;
            const bool ok = runtime.ops(list).add_docking_node(runtime, list, stack, face);
            quiet = true;
            std::printf("answer\t%d\nstack%s\nlinking", int(ok), text().c_str());
            for (int i = 0; i < 4; ++i) std::printf("\t%d", int(dock.linking[i]));
            std::printf("\n");
        } else if (what == 5) {
            // A widget gets a child: it is told, and so are its owners up to the scene.
            const uint32_t deep = 1 + dice(5);
            Object* owner = nullptr;
            for (uint32_t i = 0; i < deep; ++i) owner = own(made("Engine.UIPanel", "Owner" + std::to_string(i)), owner);
            auto* child = made("Engine.UIPanel", "Child");
            world.set_name(child, "WidgetTag", names().make("Child"));
            std::printf("run\tadded\t%u\n", deep);
            quiet = false, ui::insert_first(runtime, owner, child), quiet = true;
        } else {
            // A store and its player, the list that it has not, and the name of the store of the pictures.
            auto* store = made("Engine.UIDataStore", "Store");
            auto* player = dice(4) ? made("Engine.LocalPlayer", "Player") : nullptr;
            const auto& ops = ui::provider(store);
            std::printf("run\tregistered\t%s\n", id(player).c_str());
            quiet = false, ops.registered(runtime, store, player), quiet = true;
            std::printf("run\tunregistered\t%s\n", id(player).c_str());
            quiet = false, ops.unregistered(runtime, store, player), quiet = true;
            std::printf("run\tno list\nanswer\t%d\n", int(ops.resolve_list(runtime, store, "Anything") != nullptr));
            std::printf("run\tpictures\n");
            auto* images = made("Engine.UIDataStore_Images", "Pictures");
            auto* client = made("Engine.DataStoreClient", "Client");
            ui::add_store(runtime, client, images, nullptr);
            for (const char* tag : {"Images", "SceneData", "Fonts"})
                if (ui::find_store(client, tag) == images) std::printf("tag\t%s\n", tag);
        }
        std::printf("done\n");
    }
    return 0;
}

}  // namespace amr
