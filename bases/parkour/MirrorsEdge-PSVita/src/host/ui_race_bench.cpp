#include <cstdio>
#include <cstring>
#include <map>

#include "core/config.h"
#include "core/linker.h"
#include "core/ui/base.h"
#include "core/ui/data.h"
#include "core/ui/widget_objects.h"
#include "core/ui/widget_race.h"
#include "host/ui_widget_bench.h"

namespace amr {
namespace {
void put(const char* what, std::initializer_list<float> values, const char* more = "") {
    std::printf("%s", what);
    for (const float v : values) {
        uint32_t n;
        std::memcpy(&n, &v, sizeof n);
        std::printf("\t%u", n);
    }
    std::printf("%s\n", more);
}
}  // namespace

int ui_race_bench(Linker& linker, const ConfigDb& config, uint32_t seed, int count) {
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    world.set_game_config(config);
    ui::Runtime runtime(world, vm);
    std::string error;
    if (!runtime.bind_layout(&error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    ui::add_base(runtime);
    ui::add_widgets(runtime);
    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    // Whole numbers, halves and any others: the roundings are what can differ.
    const auto some = [&](int range) {
        const float v = float(dice(uint32_t(range)));
        const uint32_t kind = dice(4);
        return kind == 0 ? v : kind == 1 ? v + .5f : v + float(dice(100000)) / 100000.f;
    };
    const auto* type = linker.find_class("TdGame.TdUIRaceProgressBar");
    auto* update = linker.find_function(type, names().make("UpdateSectionData"));
    const auto fill = [](Object* o, const char* name, const std::vector<float>& values) {
        auto& list = *reinterpret_cast<ScriptArray*>(ui::slot(o, name));
        array_resize(list, int32_t(values.size()), sizeof(float));
        std::copy(values.begin(), values.end(), static_cast<float*>(list.data));
    };
    // The panel of the part of the screen that every television shows, 0x00e996b0.
    ui::WidgetOps quiet;
    quiet.position_changed = [](ui::Runtime&, Object*) {};
    quiet.invalidate_position = [](ui::Runtime&, Object*, ui::Face) {};
    ui::widget_class(runtime, "Engine.UIObject", quiet);
    auto* client = vm.new_object(linker.find_class("TdGame.TdGameUISceneClient"), nullptr, names().make("Client"));
    for (int n = 0; n < count; ++n) {
        static const float kScreens[][2] = {{960, 544}, {1280, 720}, {640, 480}, {1024, 768}, {1920, 1200}, {480, 800}, {1366, 768}};
        auto* scene = vm.new_object(linker.find_class("Engine.UIScene"), nullptr, names().make("Scene"));
        auto* panel = vm.new_object(linker.find_class("Engine.UISafeRegionPanel"), nullptr, names().make("Panel"));
        float size[2] = {kScreens[dice(7)][0], 0.f};
        for (const auto& screen : kScreens)
            if (screen[0] == size[0]) size[1] = screen[1];
        if (!dice(4)) size[0] = some(2000), size[1] = some(1200);
        std::memcpy(scene->props + runtime.impl().fields.client, &client, sizeof client);
        std::memcpy(scene->props + runtime.impl().fields.viewport, size, sizeof size);
        world.set_object(panel, "OwnerScene", scene);
        world.set_object(panel, "AutoAlignment", nullptr);
        for (int i = 0; i < 4; ++i) ui::position_of(runtime, panel).scale[i] = ui::Scale::PixelViewport;
        const uint8_t type = uint8_t(dice(2));
        const bool narrow = dice(2) != 0, full = dice(2) != 0, wide = dice(2) != 0;
        const std::vector<float> parts = {float(dice(1000)) / 1000.f, float(dice(1000)) / 1000.f};
        fill(panel, "RegionPercentages", parts);
        *ui::slot(panel, "RegionType") = type;
        world.set_bool(panel, "bForce4x3AspectRatio", narrow);
        world.set_bool(panel, "bUseFullRegionIn4x3", full);
        world.set_bool(panel, "bForce16x9AspectRatio", wide);
        runtime.ops(panel).resolve_face(runtime, panel, ui::Left);
        std::printf("region\t%d\t%d", type, narrow | full << 1 | wide << 2);
        put("", {size[0], size[1], parts[0], parts[1]});
        const auto& v = ui::position_of(runtime, panel).value;
        put("edges", {v[0], v[1], v[2], v[3]});
    }
    for (int n = 0; n < count; ++n) {
        auto* o = vm.new_object(const_cast<Class*>(type), nullptr, names().make("Bar"));
        ui::RaceBar bar;
        const uint8_t kind = uint8_t(dice(9) ? dice(2) : 2);
        const bool yards = dice(2) != 0;
        bar.lying = dice(3) != 0;
        bar.shaded = dice(2) != 0;
        bar.edges[0] = some(900), bar.edges[1] = some(500);
        bar.edges[2] = bar.edges[0] + some(900), bar.edges[3] = bar.edges[1] + some(400);
        bar.across = float(dice(1000)) / 1000.f;
        bar.shadow[0] = float(dice(200)) / 1000.f, bar.shadow[1] = float(dice(200)) / 1000.f;
        const size_t parts = dice(7);
        std::vector<float> data;
        for (size_t i = 0; i < parts; ++i) {
            const float v = some(dice(3) ? 90 : 4000);
            data.push_back(kind == 0 && dice(2) ? -v : v);
            bar.parts.push_back(float(dice(1000)) / 1000.f);
        }
        std::printf("round\t%d\t%d\t%d\t%d\t%zu\n", kind, yards, bar.lying, bar.shaded, parts);
        put("bar", {bar.edges[0], bar.edges[1], bar.edges[2], bar.edges[3], bar.across, bar.shadow[0], bar.shadow[1]});
        for (size_t i = 0; i < parts; ++i) put("part", {data[i], bar.parts[i]});

        // Through the object, as a scene does. Without a profile it is metres.
        fill(o, "SectionData", data);
        fill(o, "SectionPctLength", bar.parts);
        *ui::slot(o, "BarType") = kind;
        std::copy_n(bar.edges, 4, ui::bounds_of(runtime, o));
        world.set_bool(o, "bHorisontalBar", bar.lying);
        world.set_bool(o, "bDrawDropShadow", bar.shaded);
        world.set_float(o, "BarPctPosition", bar.across);
        std::map<const Object*, int> pictures;
        const char* const fields[] = {"TopBar", "MiddleBar", "BottomBar"};
        std::string there;
        for (int i = 0; i < 9; ++i) {
            const Property* p = nullptr;
            auto* at = ui::slot(o, fields[i / 3], &p) + i % 3 * p->elem_size;
            auto* picture = dice(8) ? vm.new_object(linker.find_class("Engine.Texture2D"), nullptr, names().make("Picture")) : nullptr;
            std::memcpy(at, &picture, sizeof picture);
            if (picture) pictures[picture] = i;
            there += "\t" + std::to_string(int(picture != nullptr));
        }
        std::printf("pictures%s\n", there.c_str());
        ui::DrawList list;
        const bool late = parts && dice(2);  // the texts are missing: the first picture only makes them
        if (!late) vm.call(o, update, nullptr);
        runtime.ops(o).render(runtime, o, list);
        std::printf("run\t%d\t%zu\n", late, list.quads.size());
        if (late) runtime.ops(o).render(runtime, o, list);
        const auto& texts = apt::property(o, "SectionTexts").array();
        const auto& ids = apt::property(o, "SectionTextureId").array();
        for (int32_t i = 0; i < texts.num; ++i)
            std::printf("says\t%d\t%s\n", static_cast<const int32_t*>(ids.data)[i],
                        str_get(static_cast<const ScriptArray*>(texts.data)[i]).c_str());
        if (kind == 1 && yards)
            for (const int32_t v : ui::race_numbers(data, 1.0936133f)) std::printf("yards\t%d\n", v);
        for (const auto& q : list.quads)
            put(("tile\t" + std::to_string(pictures[q.texture])).c_str(),
                {q.x[0], q.y[0], q.x[1], q.y[1], q.x[2], q.y[2], q.x[3], q.y[3]});

        const auto place = ui::race_place(bar);
        float end = place.length;
        for (size_t i = 0; i < size_t(texts.num); ++i) {
            const int32_t w = int32_t(dice(120)), h = int32_t(dice(40));
            ui::RaceText text, shadow;
            ui::race_texts(bar, place, i, w, h, end, text, shadow);
            std::printf("size\t%d\t%d\n", w, h);
            put("text", {text.x, text.y}, text.whole ? "\t1" : "\t0");
            if (bar.lying && bar.shaded) put("text", {shadow.x, shadow.y}, "\t0");
        }
        std::printf("done\n");
    }
    return 0;
}

}  // namespace amr
