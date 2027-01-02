#include "host/ui_widget_bench.h"

#include <cstdio>
#include <cstring>
#include <map>

#include "core/config.h"
#include "core/linker.h"
#include "core/ui/base.h"
#include "core/ui/data.h"
#include "core/ui/widget_objects.h"

namespace amr {
namespace {

using ui::FieldValue;

// What the store has in this round.
FieldValue held;
bool known = false;
std::vector<int32_t> rows;
std::vector<std::string> cells;
uint32_t enabled = 0;
Object *widget = nullptr, *store = nullptr;

uint32_t bits(float v) {
    uint32_t n;
    std::memcpy(&n, &v, sizeof n);
    return n;
}
std::string line_of(const FieldValue& v) {
    std::string out = std::to_string(int(v.type)) + "\t'" + v.text + "\t" + std::to_string(int(v.image != nullptr));
    for (const float part : {v.current, v.minimum, v.maximum, v.nudge}) out += "\t" + std::to_string(bits(part));
    return out + "\t" + std::to_string(int(v.whole_numbers));
}
template <class... T>
void call(const char* format, T... values) {
    std::printf("call\t");
    std::printf(format, values...);
    std::printf("\n");
}

class Fake : public ui::Provider {
    bool parse(ui::Runtime&, Object* self, const std::string& markup, ui::Target& out) const override {
        out.provider = self, out.field = markup;
        return true;
    }
    bool writable(ui::Runtime&, Object*) const override { return true; }
    bool get(ui::Runtime&, Object*, const std::string& field, int32_t, FieldValue& out) const override {
        call("read %s", field.c_str());
        if (field == "Field.Nested") {
            out.text = "<Fake:Field.Leaf>x";
            return out.set = true;
        }
        if (field == "Field.Leaf") {
            out.text = "leaf";
            return out.set = true;
        }
        out = held;
        return known;
    }
    bool set(ui::Runtime&, Object*, const std::string& field, int32_t, const FieldValue& value) const override {
        call("write %s %s", field.c_str(), line_of(value).c_str());
        return known;
    }
};

// What a super class would do. The bench of the tree proves those.
struct Above {
    static void initialize(ui::Runtime&, Object* o, Object*, Object*) {
        if (o == widget) call("above initialize");
    }
    static void invalidate(ui::Runtime&, Object*, ui::Face face) { call("above invalidate %d", face); }
    static void resolve(ui::Runtime&, Object*, ui::Face face) { call("above resolve %d", face); }
    static bool docking(ui::Runtime&, Object*, std::vector<ui::DockingNode>&, ui::Face face) {
        call("above docking %d", face);
        return true;
    }
    static bool gain(ui::Runtime&, Object*, Object*, int32_t, bool) { return call("above gain"), true; }
    static bool lose(ui::Runtime&, Object*, Object*, int32_t) { return call("above lose"), true; }
};

}  // namespace

int ui_widget_bench(Linker& linker, const ConfigDb& config, uint32_t seed, int count) {
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    world.set_game_config(config);
    ui::Runtime runtime(world, vm);
    std::string error;
    if (!runtime.bind_layout(&error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    ui::add_base(runtime);
    ui::add_widgets(runtime);
    ui::provider_class("UIDataStore_OnlineStats", std::make_unique<Fake>());
    ui::WidgetOps above;
    above.initialize = Above::initialize;
    above.invalidate_position = Above::invalidate;
    above.resolve_face = Above::resolve;
    above.add_docking_node = Above::docking;
    above.gain_focus = Above::gain;
    above.lose_focus = Above::lose;
    for (const char* path : {"Engine.UIScreenObject", "Engine.UIObject", "TdGame.TdUIObject"}) ui::widget_class(runtime, path, above);
    ui::StoreOps list;
    list.rows = [](ui::Runtime&, Object*, const std::string&, std::vector<int32_t>& out) {
        out = rows;
        return true;
    };
    list.enabled = [](ui::Runtime&, Object*, const std::string&, int32_t row) { return (enabled >> (row & 31) & 1) != 0; };
    list.cell = [](ui::Runtime&, Object*, const std::string& field, int32_t row, Name tag, FieldValue& out) {
        call("cell %s %d %s", field.c_str(), row, names().str(tag).c_str());
        out.text = cells[size_t(row) % cells.size()];
        return !out.text.empty();
    };
    ui::store_class(runtime, "Engine.UIDataStore_OnlineStats", list);

    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    const auto made = [&](const char* path, Object* outer = nullptr) {
        auto* o = vm.new_object(linker.find_class(path), outer, names().make("Thing"));
        ui::own_components(runtime, o);
        return o;
    };
    const auto at = [](Object* o, const char* name) { return const_cast<uint8_t*>(apt::property(o, name).data); };

    store = made("Engine.UIDataStore_OnlineStats");
    world.set_name(store, "Tag", names().make("Fake"));
    runtime.stores = made("Engine.DataStoreClient");
    ui::add_store(runtime, runtime.stores, store, nullptr);
    auto* picture = made("Engine.Texture2D");

    static const char* const kParts[] = {"StringRenderComponent", "CaptionRenderComponent", "BackgroundImageComponent", "LabelBackground",
                                         "ImageComponent", "SliderBarImageComponent", "MarkerImageComponent", "ArrowLeftButton",
                                         "ArrowRightButton"};
    std::map<const Object*, std::string> name;
    bool quiet = true;
    runtime.impl().probe = [&](Object* o, const std::string& what, bool*) {
        if (quiet) return true;
        if (o && o->outer == widget && !name.count(o)) {  // an arrow that the button has just made
            if (names().str(o->name) == "DecrementButton") name[o] = "ArrowLeftButton";
            if (names().str(o->name) == "IncrementButton") name[o] = "ArrowRightButton";
        }
        const auto it = name.find(o);
        if (o == widget && (what == "restyle" || what.rfind("On", 0) == 0 || what.rfind("UIEvent", 0) == 0)) call("%s", what.c_str());
        else if (it != name.end()) call("%s %s", it->second.c_str(), what.c_str());
        else if (what.rfind("sound", 0) != 0) return false;
        return true;
    };

    static const char* const kKinds[] = {"Engine.UILabel", "Engine.UIButton", "Engine.UILabelButton", "Engine.UIImage",
                                         "Engine.UISlider", "TdGame.UITdOptionButton", "TdGame.TdUIButtonBarButton"};
    static const char* const kTexts[] = {"", "edge", "EDGE", "Edge_p", "0.75", "12", "x<", "<Fake:Field>", "a <Fake:Field.Nested> b",
                                         "<Nobody:Field>z", "one<Fake:Field>two<Fake:Field>", "<Broken"};
    for (int n = 0; n < count; ++n) {
        quiet = true;
        const uint32_t kind = dice(7);
        const bool option = kind == 5, slider = kind == 4;
        auto* scene = made("Engine.UIScene");
        widget = made(kKinds[kind]);
        world.set_object(widget, "OwnerScene", scene);
        world.set_bool(widget, "bInitialized", true);
        std::printf("round\t%s\n", names().str(widget->cls->name).c_str());
        const bool arrows = dice(4) != 0;
        name.clear();
        for (const char* part : kParts) {
            if (!apt::find_property(widget->cls, part)) continue;
            const bool arrow = std::strncmp(part, "Arrow", 5) == 0;
            auto* one = arrow ? (arrows ? made("Engine.UIButton", widget) : nullptr) : world.get_object(widget, part);
            if (!one && !arrow) one = made(std::strstr(part, "Render") ? "Engine.UIComp_DrawString" : "Engine.UIComp_DrawImage", widget);
            if (!arrow && dice(6) == 0 && !(option && std::strstr(part, "Render"))) one = nullptr;
            world.set_object(widget, part, one);
            const bool waiting = dice(3) == 0;
            if (one) name[one] = part, ui::drawn(runtime).strings[one].waiting = waiting;
            std::printf("part\t%s\t%d\t%d\n", part, int(one != nullptr), int(waiting));
        }
        const auto text = [&](uint32_t some = 12) { return std::string(kTexts[dice(some)]); };
        // The store and what it has.
        known = dice(5) != 0;
        held = {};
        held.text = text(6);
        if (dice(4) == 0) held.image = picture;
        if (dice(2)) {
            held.type = ui::FieldType::RangeProperty;
            if (dice(4)) held.current = float(dice(100)) / 8.f, held.maximum = float(dice(20)), held.nudge = float(dice(2)) / 8.f;
            held.whole_numbers = dice(4) == 0;
            held.image = nullptr;
        }
        const bool ranged = held.current != 0.f || held.minimum != 0.f || held.maximum != 0.f || held.nudge != 0.f || held.whole_numbers;
        held.set = held.type == ui::FieldType::RangeProperty ? ranged : !held.text.empty() || held.image;
        std::printf("held\t%d\t%s\n", int(known), line_of(held).c_str());
        const bool source = dice(6) != 0;
        if (const char* field = apt::find_property(widget->cls, "CaptionDataSource") ? "CaptionDataSource"
                                : apt::find_property(widget->cls, "ImageDataSource") ? "ImageDataSource"
                                : apt::find_property(widget->cls, "DataSource") ? "DataSource" : nullptr; field && (option || slider)) {
            const auto markup = apt::property(widget, field).field("MarkupString");
            str_set(*reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(markup.data)), source ? "<Fake:Field>" : "<Nobody:Field>");
        }
        std::printf("source\t%d\n", int(source));
        const int32_t player = int32_t(dice(3)) - 1;
        if (option) {
            rows.clear(), cells.clear();
            const uint32_t size = dice(6);
            for (uint32_t i = 0; i < size; ++i) rows.push_back(int32_t(3 + 2 * i));
            for (int i = 0; i < 5; ++i) cells.push_back(text(6));
            enabled = dice(3) ? ~0u : dice(1u << 16);
            std::printf("rows\t%u\t%u\n", size, enabled);
            std::printf("cells");
            for (const auto& cell : cells) std::printf("\t'%s", cell.c_str());
            std::printf("\n");
            const int32_t index = int32_t(dice(size + 2)) - 1;
            ui::set_number(widget, "CurrentIndex", index);
            const bool wrap = dice(2), all = dice(2), tagged = dice(2), focused = dice(2);
            world.set_bool(widget, "bWrapOptions", wrap);
            world.set_bool(widget, "bIncludeDisabledItems", all);
            world.set_name(widget, "CellTag", tagged ? names().make("Cell") : Name{});
            auto& stack = *reinterpret_cast<ScriptArray*>(at(widget, "StateStack"));
            array_resize(stack, focused, sizeof(Object*));
            if (focused) {
                auto* state = made("Engine.UIState_Focused", widget);
                *at(state, "PlayerIndexMask") = 1;
                static_cast<Object**>(stack.data)[0] = state;
            }
            std::printf("option\t%d\t%d\t%d\t%d\t%d\n", index, int(wrap), int(all), int(tagged), int(focused));
        }
        if (slider) {
            const float parts[] = {float(dice(64)) / 8.f, 0.f, float(1 + dice(12)), 0.f};
            std::memcpy(at(widget, "SliderValue"), parts, sizeof parts);
            const bool whole = dice(3) == 0;
            const auto flag = apt::property(widget, "SliderValue").field("bIntRange");
            bool_set(flag.property, const_cast<uint8_t*>(flag.data), whole);
            std::printf("range\t%u\t%u\t%u\t%u\t%d\n", bits(parts[0]), bits(parts[1]), bits(parts[2]), bits(parts[3]), int(whole));
        }
        // One call.
        const auto& ops = runtime.ops(widget);
        const auto face = ui::Face(dice(4));
        const uint32_t what = option && !arrows ? 4 : option || slider ? dice(option ? 16 : 9) : dice(7);  // the PC cannot run without arrows
        const auto run = [&](const char* order, int a = 0, int b = 0, const std::string& more = "") {
            std::printf("run\t%s\t%d\t%d\t'%s\n", order, a, b, more.c_str());
            quiet = false;
        };
        bool answered = false, answer = false;
        const auto script = [&](const char* function, const std::vector<ui::Arg>& given) {
            ui::event_call(runtime, widget, function, given, &answer);
        };
        if (what == 0) {
            run("invalidate", face), ops.invalidate_position(runtime, widget, face);
        } else if (what == 1) {
            run("formatting");
            if (ops.refresh_formatting) ops.refresh_formatting(runtime, widget);
        } else if (what == 2) {
            run("resolve", face), ops.resolve_face(runtime, widget, face);
        } else if (what == 3) {
            std::vector<ui::DockingNode> stack;
            run("docking", face), ops.add_docking_node(runtime, widget, stack, face);
        } else if (what == 4) {
            run("initialize"), ops.initialize(runtime, widget, scene, nullptr);
        } else if (option && what < 16) {
            answered = true;
            const int32_t index = int32_t(dice(8)) - 1;
            if (what == 5) run("gain"), answer = ops.gain_focus(runtime, widget, nullptr, 0, false);
            if (what == 6) run("lose"), answer = ops.lose_focus(runtime, widget, nullptr, 0);
            if (what == 7 || what == 8) run("choose", index), script("SetCurrentIndex", {index}), answered = false;
            if (what == 9) run("next"), script("SetNextValue", {}), answered = false;
            if (what == 10) run("previous"), script("SetPrevValue", {}), answered = false;
            if (what == 11 || what == 12) run("refresh"), answer = ops.refresh_value(runtime, widget, -1);
            if (what == 13) run("save"), answer = ops.save_value(runtime, widget, -1);
            if (what == 14) run("allowed"), script("IsCurrentElementEnabled", {});
            if (what == 15) run("arrows"), script("UpdateArrowStates", {}), answered = false;
        } else if (slider) {
            answered = true;
            if (what == 5 || what == 6) run("refresh"), answer = ops.refresh_value(runtime, widget, -1);
            if (what == 7) run("save"), answer = ops.save_value(runtime, widget, -1);
            if (what == 8) run("changed", player), ops.value_changed(runtime, widget, player, 0), answered = false;
        } else {
            auto* string = world.get_object(widget, "StringRenderComponent");
            if (string) {
                // The pieces of a text.
                auto value = text();
                if (dice(8) == 0) world.set_bool(string, "bIgnoreMarkup", true);
                const bool plain = world.get_bool(string, "bIgnoreMarkup");
                ui::set_text(runtime, string, value);
                auto& state = ui::drawn(runtime).strings[string];
                state.value.assign(value.begin(), value.end());
                run("pieces", plain, 0, value), ui::parse_text(runtime, string, ui::StyleValue{});
                quiet = true;
                for (size_t i = 0; i < state.source.size(); ++i)
                    std::printf("piece\t%d\t'%s\n", int(state.source[i].picture),
                                state.source[i].picture ? "" : std::string(state.source[i].text.begin(), state.source[i].text.end()).c_str());
                std::printf("pieces\t%zu\n", state.source.size());
                if (kind == 2 || kind == 6) {
                    value = text(4);
                    run("caption", 0, 0, value);
                    const auto now = ui::text_of(runtime, string, true);
                    std::printf("now\t'%s\n", now.c_str());
                    ui::write_caption(runtime, widget, value);
                }
            }
        }
        quiet = true;
        if (answered) std::printf("answer\t%d\n", int(answer));
        std::printf("done\n");
        if (what == 4) {
            if (kind == 6)
                if (auto* back = world.get_object(widget, "BackgroundImageComponent"))
                    std::printf("tag\t%s\n", names().str(apt::property(back, "ImageStyle").field("DefaultStyleTag").as<Name>(PropKind::Name)).c_str());
            if (option) {
                const auto& kids = ui::children_of(runtime, widget);
                std::printf("children");
                for (int32_t i = 0; i < kids.num; ++i) {
                    auto* kid = ui::child_of(runtime, widget, i);
                    std::printf("\t%s\t%d", names().str(kid->name).c_str(), apt::property(kid, "PrivateFlags").as<int32_t>(PropKind::Int) & 0x827);
                }
                std::printf("\n");
                auto region = apt::property(world.get_object(widget, "StringRenderComponent"), "ClampRegion");
                region.data += region.property->elem_size;
                std::printf("clamp\t%d\n", int(region.field("bSubregionEnabled").flag()));
            }
        }
        if (option) std::printf("index\t%d\n", apt::property(widget, "CurrentIndex").as<int32_t>(PropKind::Int));
        if (slider) {
            const auto range = apt::property(widget, "SliderValue");
            std::printf("value");
            for (const char* part : {"CurrentValue", "MinValue", "MaxValue", "NudgeValue"})
                std::printf("\t%u", bits(range.field(part).as<float>(PropKind::Float)));
            std::printf("\t%d\n", int(range.field("bIntRange").flag()));
        }
        ui::drawn(runtime).strings.clear();
    }
    return 0;
}

}  // namespace amr
