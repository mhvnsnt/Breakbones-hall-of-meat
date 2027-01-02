#include <cstdio>
#include <cstring>
#include <map>
#include <memory>

#include "core/config.h"
#include "core/linker.h"
#include "core/ui/base.h"
#include "core/ui/data.h"
#include "core/ui/widget_objects.h"
#include "host/ui_widget_bench.h"

namespace amr {
namespace {

std::vector<int32_t> rows, held;  // the elements of the store, and the ones it holds as chosen
std::vector<std::string> cells;
uint32_t enabled = ~0u;
bool known = true, quiet = true, above_answer = true;
int mutex[2] = {};  // UIList.SetIndexMutex, ValueChangeNotificationMutex
Object *widget = nullptr, *events[2] = {};
const std::vector<ui::Arg>** given = nullptr;

void say(const std::string& what) {
    if (!quiet) std::printf("call\t%s\n", what.c_str());
}
std::string joined(const std::vector<int32_t>& values) {
    std::string out;
    for (const int32_t v : values) out += " " + std::to_string(v);
    return out;
}
int32_t number(const Object* o, const char* name) { return apt::property(o, name).as<int32_t>(PropKind::Int); }
std::vector<int32_t> numbers(const Object* o, const char* name) {
    const auto array = apt::property(o, name).array();
    const auto* data = static_cast<const int32_t*>(array.data);
    return std::vector<int32_t>(data, data + array.num);
}

class Fake : public ui::Provider {
    bool parse(ui::Runtime&, Object* self, const std::string& markup, ui::Target& out) const override {
        out.provider = self, out.field = markup;
        return true;
    }
    bool writable(ui::Runtime&, Object*) const override { return true; }
    bool get(ui::Runtime&, Object*, const std::string&, int32_t, ui::FieldValue& out) const override {
        say("read");
        out.rows = held;
        return known;
    }
    bool set(ui::Runtime&, Object*, const std::string&, int32_t, const ui::FieldValue& value) const override {
        say("write " + std::to_string(int(value.type)) + joined(value.rows));
        return known;
    }
};

// What a super class would do. The bench of the tree proves those.
struct Above {
    static void initialize(ui::Runtime&, Object*, Object*, Object*) { say("above initialize"); }
    static bool deactivate(ui::Runtime&, Object*, Object*, int32_t) { return say("above deactivate"), above_answer; }
    static bool key(ui::Runtime&, Object*, const ui::InputEvent&) { return say("above key"), above_answer; }
    static void changed(ui::Runtime&, Object*, int32_t, int32_t) { say("above changed"); }
    static bool navigate(ui::Runtime&, Object*, Object*, ui::Face face, int32_t) { return say("navigate " + std::to_string(face)), true; }
};

// The questions and the locks of UIList.uc, and what the bench hears of the rest.
bool hear(Object* o, const std::string& what, bool* result) {
    if (quiet) return true;
    if (what.rfind("sound", 0) == 0) return say(what), true;
    if (o != widget) return false;
    if (what == "NotifyDataStoreValueUpdated") return false;
    const auto lock = [](int which, int by) { mutex[which] = std::max(mutex[which] + by, 0); };
    if (what == "IsSetIndexEnabled" || what == "IsValueChangeNotificationEnabled") {
        if (result) *result = mutex[what[2] == 'V'] == 0;
        return true;
    }
    if (what == "DisableSetIndex") lock(0, 1);
    if (what == "EnableSetIndex") lock(0, -1);
    if (what == "IncrementAllMutexes") lock(0, 1), lock(1, 1);
    if (what == "DecrementAllMutexes") lock(0, -1), lock(1, -1);
    if (what == "HearRefresh" && result) *result = above_answer;
    say(what == "DecrementAllMutexes" ? what + " " + std::to_string((**given)[0].number) : what);
    if (what == "UIEvent_ListIndexChanged")
        say("event " + std::to_string(number(events[0], "PreviousIndex")) + " " + std::to_string(number(events[0], "CurrentIndex")));
    if (what == "UIEvent_SubmitListData") say("event " + std::to_string(number(events[1], "SelectedItem")));
    return true;
}

}  // namespace

int ui_list_bench(Linker& linker, const ConfigDb& config, uint32_t seed, int count) {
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
    above.deactivate_state = Above::deactivate;
    above.input_key = Above::key;
    above.value_changed = Above::changed;
    above.navigate = Above::navigate;
    ui::widget_class(runtime, "Engine.UIObject", above);
    ui::StoreOps list;
    list.rows = [](ui::Runtime&, Object*, const std::string&, std::vector<int32_t>& out) {
        out = rows;
        return true;
    };
    list.enabled = [](ui::Runtime&, Object*, const std::string&, int32_t row) { return (enabled >> (row & 31) & 1) != 0; };
    list.cell = [](ui::Runtime&, Object*, const std::string& field, int32_t row, Name tag, ui::FieldValue& out) {
        const auto column = names().str(tag);
        say("cell " + field + " " + std::to_string(row) + " " + column);
        out.text = cells[size_t(row * 3 + column.back() - '0') % cells.size()];
        return !out.text.empty();
    };
    ui::store_class(runtime, "Engine.UIDataStore_OnlineStats", list);
    runtime.impl().probe = hear;
    given = &runtime.impl().given;

    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    const auto made = [&](const char* path, Object* outer = nullptr) {
        auto* o = vm.new_object(linker.find_class(path), outer, names().make("Thing"));
        ui::own_components(runtime, o);
        return o;
    };
    const auto resize = [](const apt::Value& array, int32_t to) {
        array_resize(*reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(array.data)), to, int32_t(prop_element_stride(prop_inner(array.property))));
    };
    auto* store = made("Engine.UIDataStore_OnlineStats");
    world.set_name(store, "Tag", names().make("Fake"));
    runtime.stores = made("Engine.DataStoreClient");
    ui::add_store(runtime, runtime.stores, store, nullptr);

    static const char* const kTexts[] = {"", "edge", "Edge", "b", "a", "12", "7", "0.75", "Zed", "faith"};
    static const char* const kAliases[] = {"SubmitListSelection", "MoveSelectionUp", "MoveSelectionDown", "MoveSelectionLeft", "MoveSelectionRight",
                                           "SelectFirstElement", "SelectLastElement", "SelectAllItems", "PageUp", "PageDown", "Consume"};
    static const char* const kCues[] = {"SubmitDataSuccessCue", "SubmitDataFailedCue", "DecrementIndexCue", "IncrementIndexCue",
                                        "NavigateUpCue", "NavigateDownCue", "NavigateRightCue"};
    for (int n = 0; n < count; ++n) {
        quiet = true;
        auto* scene = made("Engine.UIScene");
        widget = made("Engine.UIList");
        world.set_object(widget, "OwnerScene", scene);
        world.set_bool(widget, "bInitialized", true);
        world.set_object(widget, "VerticalScrollbar", nullptr);
        const bool shown = dice(2);
        world.set_bool(scene, "bIssuedPreRenderCallback", shown);
        for (const char* cue : kCues) world.set_name(widget, cue, names().make(cue));
        const uint32_t columns = 1 + dice(3), wrap = dice(3), visible = dice(6);
        const bool any = dice(3) == 0, many = dice(2), source = dice(7) != 0, hears = dice(6) == 0;
        world.set_byte(widget, "WrapType", uint8_t(wrap));
        world.set_byte(widget, "CellLinkType", 2);
        world.set_bool(widget, "bAllowDisabledItemSelection", any);
        world.set_bool(widget, "bEnableMultiSelect", many);
        world.set_bool(widget, "bUpdateItemUnderCursor", false);
        ui::set_number(widget, "MaxVisibleItems", int32_t(visible));
        ui::set_number(widget, "Index", -1);
        ui::set_number(widget, "TopIndex", -1);
        auto* presenter = world.get_object(widget, "CellDataComponent");
        if (!presenter) presenter = made("Engine.UIComp_ListPresenter", widget), world.set_object(widget, "CellDataComponent", presenter);
        const auto schema = apt::property(presenter, "ElementSchema").field("Cells");
        resize(schema, 0), resize(schema, int32_t(columns));
        for (uint32_t c = 0; c < columns; ++c) {
            const Name tag = names().make("Col" + std::to_string(c));
            std::memcpy(const_cast<uint8_t*>(schema.element(int32_t(c)).field("CellDataField").data), &tag, sizeof tag);
        }
        const auto states = apt::property(widget, "InactiveStates");
        const bool dims = dice(3) != 0;
        resize(states, dims ? 2 : 1);
        for (int k = 0; k < states.array().num; ++k) {
            auto* state = made(k ? "Engine.UIState_Disabled" : "Engine.UIState_Enabled", widget);
            std::memcpy(const_cast<uint8_t*>(states.element(k).data), &state, sizeof state);
        }
        const bool sorts = dice(4) != 0;
        auto* sorter = sorts ? made("Engine.UIComp_ListElementSorter", widget) : nullptr;
        world.set_object(widget, "SortComponent", sorter);
        const int32_t first = int32_t(dice(6)) - 1, second = int32_t(dice(6)) - 1, reverse = int32_t(dice(4));
        if (sorter) {
            ui::set_number(sorter, "InitialSortColumn", first), ui::set_number(sorter, "InitialSecondarySortColumn", second);
            ui::set_number(sorter, "PrimarySortColumn", first), ui::set_number(sorter, "SecondarySortColumn", second);
            world.set_bool(sorter, "bReversePrimarySorting", reverse & 1);
            world.set_bool(sorter, "bReverseSecondarySorting", reverse >> 1 & 1);
        }
        auto* provider = made("Engine.UIComp_Event", widget);
        auto* sequence = made("Engine.UISequence", provider);
        world.set_object(widget, "EventProvider", provider);
        world.set_object(provider, "EventContainer", sequence);
        events[0] = made("Engine.UIEvent_ListIndexChanged", sequence), events[1] = made("Engine.UIEvent_SubmitListData", sequence);
        const auto objects = apt::property(sequence, "SequenceObjects");
        resize(objects, 2);
        std::memcpy(objects.array().data, events, sizeof events);
        auto& markup = *reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(apt::property(widget, "DataSource").field("MarkupString").data));
        str_set(markup, source ? "<Fake:Field>" : "<Nobody:Field>");
        if (hears) {
            const ScriptDelegate to{nullptr, names().make("HearRefresh")};
            std::memcpy(const_cast<uint8_t*>(apt::property(widget, "__OnRefreshSubscriberValue__Delegate").data), &to, sizeof to);
        }
        for (const char* name : {"__OnSubmitSelection__Delegate", "__OnListElementsSorted__Delegate"}) {
            const ScriptDelegate to{nullptr, names().make(std::string(name).substr(4, 6) + "Heard")};
            if (dice(3)) std::memcpy(const_cast<uint8_t*>(apt::property(widget, name).data), &to, sizeof to);
            const auto bound = apt::property(widget, name).as<ScriptDelegate>(PropKind::Delegate).function;
            std::printf("%s\t%s\n", name, names().str(bound).c_str());
        }
        mutex[0] = dice(8) == 0, mutex[1] = dice(5) == 0;
        std::printf("round\t%u\t%u\t%u\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\n", columns, wrap, visible, int(any), int(many), int(source),
                    int(hears), int(shown), int(sorts), first, second, reverse, mutex[0], mutex[1], int(dims));
        ui::list_asks_layout(runtime, widget);  // a new list asks: the PC side starts after that
        for (int step = 0; step < 9; ++step) {
            quiet = true;
            if (step == 0 || dice(3) == 0) {
                if (step == 0 || dice(3)) rows.clear();
                const uint32_t more = dice(9);
                const int32_t start = rows.empty() ? int32_t(dice(4)) : rows.back() + 1;
                for (uint32_t i = 0; i < more; ++i) rows.push_back(start + int32_t(2 * i));
            }
            cells.clear(), held.clear();
            for (int i = 0; i < 11; ++i) cells.push_back(kTexts[dice(10)]);
            for (uint32_t i = dice(4); i && !rows.empty(); --i) held.push_back(rows[dice(uint32_t(rows.size()))]);
            if (dice(8) == 0) held.push_back(99);
            enabled = dice(3) ? ~0u : dice(1u << 23);
            const auto items = numbers(widget, "Items");  // the program never comes back when every element is refused
            if (!items.empty()) enabled |= 1u << (items[dice(uint32_t(items.size()))] & 31);
            known = dice(5) != 0, above_answer = dice(3) != 0;
            const uint32_t what = step == 0 ? 0 : dice(12);
            std::printf("store\t%d\t%d\t%u\nrows\t%s\nheld\t%s\ncells", int(known), int(above_answer), enabled, joined(rows).c_str(),
                        joined(held).c_str());
            for (const auto& cell : cells) std::printf("\t'%s", cell.c_str());
            std::printf("\n");
            const auto& ops = runtime.ops(widget);
            const auto run = [&](const char* order, int a = 0, int b = 0, int c = 0) {
                std::printf("run\t%s\t%d\t%d\t%d\n", order, a, b, c);
                quiet = false;
            };
            int answer = -1;
            if (what < 2) {
                run("refresh", -1), answer = ops.refresh_value(runtime, widget, -1);
            } else if (what == 2) {
                run("save"), answer = ops.save_value(runtime, widget, -1);
            } else if (what < 5) {
                const int whole = dice(4) == 0, field = int(dice(4)), other = dice(6) == 0;
                run("notify", whole, field, other);
                ui::event_call(runtime, widget, "NotifyDataStoreValueUpdated",
                               {other ? scene : store, whole, field == 0 ? names().make("Another") : field == 1 ? names().make("Field") : Name{}, nullptr, 0});
            } else if (what < 10) {
                ui::InputEvent in;
                const int alias = int(dice(11)), event = int(dice(3));
                in.player = 0, in.controller = 0, in.event = ui::KeyEvent(event), in.alias = names().make(kAliases[alias]);
                run(kAliases[alias], event), answer = ops.input_key(runtime, widget, in);
            } else if (what == 10) {
                run("deactivate"), answer = ops.deactivate_state(runtime, widget, made("Engine.UIState_Active", widget), 0);
            } else {
                run("initialize"), ops.initialize(runtime, widget, scene, nullptr);
            }
            quiet = true;
            if (answer >= 0) std::printf("answer\t%d\n", answer);
            std::printf("done\nis\t%d\t%d\t%d\t%s\t%s\t%s\n", int(ui::list_asks_layout(runtime, widget)), number(widget, "Index"), number(widget, "TopIndex"), joined(numbers(widget, "Items")).c_str(),
                        joined(numbers(widget, "SelectedItems")).c_str(), ui::list_looks(runtime, widget).c_str());
            if (sorter)
                std::printf("sorter\t%d\t%d\t%d\t%d\t%d\n", number(sorter, "InitialSortColumn"), number(sorter, "InitialSecondarySortColumn"),
                            number(sorter, "PrimarySortColumn"), number(sorter, "SecondarySortColumn"),
                            int(world.get_bool(sorter, "bReversePrimarySorting")) | int(world.get_bool(sorter, "bReverseSecondarySorting")) << 1);
        }
    }
    return 0;
}

}  // namespace amr
