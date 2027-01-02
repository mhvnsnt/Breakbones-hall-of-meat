// The order in which the widgets of the open scenes are drawn, and how much of each is seen, on random trees, for
// tools/ui_tree_bench/draw.py. What a widget draws has benches of its own: here every one only says its number.

#include <cstdio>
#include <cstring>
#include <map>

#include "core/linker.h"
#include "core/ui/base.h"
#include "host/ui_widget_bench.h"

namespace amr {
namespace {

std::map<const Object*, int> number;

void say(ui::Runtime&, Object* o, ui::DrawList& out) {
    uint32_t bits;
    std::memcpy(&bits, &out.alpha, sizeof bits);
    std::printf("draw\t%d\t%u\n", number[o], bits);
}

}  // namespace

int ui_draw_bench(Linker& linker, uint32_t seed, int count) {
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    ui::Runtime runtime(world, vm);
    std::string error;
    if (!runtime.bind_layout(&error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    ui::add_base(runtime);
    ui::add_widgets(runtime);
    const char* const kinds[] = {"Engine.UIButton", "Engine.UILabel", "Engine.UIImage", "Engine.UIPanel"};
    ui::WidgetOps told;
    told.render = say;
    for (const char* kind : kinds) ui::widget_class(runtime, kind, told);
    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    const auto give = [](Object* o, const char* field, const std::vector<Object*>& list) {
        auto& array = *reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(apt::property(o, field).data));
        array_resize(array, int32_t(list.size()), sizeof(Object*));
        if (!list.empty()) std::memcpy(array.data, list.data(), list.size() * sizeof(Object*));
    };
    const auto real = [&](Object* o, const char* field) {
        const float value = float(dice(1001)) / 1000.f;
        world.set_float(o, field, value);
        std::printf("\t%.9g", value);
    };
    for (int n = 0; n < count; ++n) {
        number.clear();
        auto* client = vm.new_object(linker.find_class("TdGame.TdGameUISceneClient"), nullptr, names().make("Client"));
        runtime.client = client;
        std::printf("round");
        real(client, "OverlaySceneAlphaModulation");
        std::printf("\n");
        std::vector<Object*> scenes;
        std::vector<std::vector<Object*>> children;
        std::vector<Object*> all;
        const int stacked = int(dice(5)), disk = dice(3) == 0;
        for (int i = 0; i < stacked + disk; ++i) {
            const size_t first = all.size();
            const int parts = 1 + int(dice(14));
            for (int k = 0; k < parts; ++k) {
                const int kind = k ? int(dice(4)) : 4;
                auto* o = vm.new_object(linker.find_class(k ? kinds[kind] : "TdGame.TdUIScene"), nullptr, names().make("Part"));
                number[o] = int(all.size());
                // The owner is the scene or a widget made before.
                const size_t owner = k ? first + dice(uint32_t(k)) : 0;
                if (k) children[owner].push_back(o);
                all.push_back(o);
                children.emplace_back();
                const bool hidden = dice(5) == 0;
                world.set_bool(o, "bHidden", hidden);
                std::printf("part\t%d\t%d\t%d", kind, k ? int(owner) : -1, hidden);
                real(o, "Opacity");
                if (!k)
                    for (const char* flag : {"bAlwaysRenderScene", "bRenderParentScenes"}) {
                        world.set_bool(o, flag, dice(3) == 0);
                        std::printf("\t%d", int(world.get_bool(o, flag)));
                    }
                std::printf("\n");
            }
            scenes.push_back(all[first]);
        }
        for (size_t i = 0; i < all.size(); ++i) {
            give(all[i], "Children", children[i]);
            // A focus for up to two players, on a child or on something else.
            const auto focus = apt::property(all[i], "FocusControls");
            auto& array = *reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(focus.data));
            array_resize(array, int32_t(dice(3)), 2 * sizeof(Object*));
            std::printf("focus\t%d", int(i));
            for (int32_t k = 0; k < array.num; ++k) {
                auto* one = !dice(4) ? nullptr : children[i].empty() || !dice(6) ? all[dice(uint32_t(all.size()))]
                                                                              : children[i][dice(uint32_t(children[i].size()))];
                Object* const pair[2] = {one, nullptr};
                std::memcpy(static_cast<uint8_t*>(array.data) + size_t(k) * sizeof pair, pair, sizeof pair);
                std::printf("\t%d", one ? number[one] : -1);
            }
            std::printf("\n");
        }
        world.set_object(client, "DiskAccessScene", disk ? scenes.back() : nullptr);
        std::printf("open\t%d\t%d\n", stacked, disk);
        if (disk) scenes.pop_back();
        give(client, "ActiveScenes", scenes);
        ui::DrawList out;
        runtime.draw(out);
        std::printf("drawn\n");
    }
    return 0;
}

}  // namespace amr
