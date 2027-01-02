#include "host/ui_action_bench.h"

#include <cstdio>
#include <cstring>
#include <map>

#include "core/config.h"
#include "core/kismet.h"
#include "core/linker.h"
#include "core/me_world.h"
#include "core/ui/base.h"
#include "core/ui/data.h"
#include "core/ui/widget_credits.h"

namespace amr {
namespace {

using ui::FieldValue;

// The value that the store or the list has in this round, and whether it knows the field.
FieldValue held;
bool known = false;
int choice[2] = {};
std::map<const Object*, int> number;
int who(const Object* o) { return o && number.count(o) ? number[o] : -1; }

uint32_t bits(float v) {
    uint32_t n;
    std::memcpy(&n, &v, sizeof n);
    return n;
}
std::string line_of(const FieldValue& v) {
    std::string out = "'" + v.text + "\t" + std::to_string(who(v.image)) + "\t";
    for (const int32_t row : v.rows) out += std::to_string(row) + " ";
    for (const float part : {v.current, v.minimum, v.maximum, v.nudge}) out += "\t" + std::to_string(bits(part));
    return out + "\t" + std::to_string(int(v.whole_numbers));
}

class Fake : public ui::Provider {
    bool parse(ui::Runtime&, Object* self, const std::string& markup, ui::Target& out) const override {
        out.provider = self, out.field = markup;
        return true;
    }
    bool writable(ui::Runtime&, Object*) const override { return true; }
    bool get(ui::Runtime&, Object*, const std::string&, int32_t, FieldValue& out) const override {
        out = held;
        return known;
    }
    bool set(ui::Runtime&, Object*, const std::string&, int32_t, const FieldValue& value) const override {
        std::printf("call\twrite\t%d\t%s\n", int(value.type), line_of(value).c_str());
        return known;
    }
};

template<int which>
void chosen(Vm& vm, Frame& f, Object*, uint8_t* out) {
    vm.finish(f);
    if (out) put_int(out, choice[which]);
}

}  // namespace

int ui_action_bench(Linker& linker, const ConfigDb& config, uint32_t seed, int count) {
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    world.set_game_config(config);
    ui::Runtime runtime(world, vm);
    std::string error;
    if (!runtime.bind_layout(&error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    ui::add_base(runtime);
    ui::add_resources(runtime);
    ui::provider_class("UIDataStore_OnlineStats", std::make_unique<Fake>());
    vm.register_native("TdGame.UITdOptionButton.GetCurrentIndex", chosen<0>);
    vm.register_native("TdGame.UITdOptionButton.GetCurrentValue", chosen<1>);
    ui::WidgetOps slider;
    slider.save_value = [](ui::Runtime&, Object* self, int32_t binding) {
        std::printf("call\tsave\t%d\t%d\n", who(self), binding);
        return true;
    };
    for (const char* path : {"Engine.UISlider", "TdGame.UITdOptionButton"}) ui::widget_class(runtime, path, slider);
    ui::StoreOps list;
    list.cell = [](ui::Runtime&, Object*, const std::string& field, int32_t row, Name tag, FieldValue& out) {
        std::printf("call\tcell\t%s\t%d\t%s\n", field.c_str(), row, names().str(tag).c_str());
        out = held;
        return known;
    };
    ui::store_class(runtime, "Engine.UIDataStore_OnlineStats", list);

    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    const auto made = [&](const char* path, Object* outer = nullptr) {
        return vm.new_object(linker.find_class(path), outer, names().make("Thing"));
    };
    const auto at = [](Object* o, const char* name) { return const_cast<uint8_t*>(apt::property(o, name).data); };
    const auto objects = [&](Object* o, const char* name, const std::vector<Object*>& all) {
        auto& array = *reinterpret_cast<ScriptArray*>(at(o, name));
        array_resize(array, int32_t(all.size()), sizeof(Object*));
        if (!all.empty()) std::memcpy(array.data, all.data(), all.size() * sizeof(Object*));
    };
    const auto text = [&] {
        static const char* const texts[] = {"", "edge_p", "Escape", "<Strings:TdUI.A>", "0.75", "x"};
        return std::string(texts[dice(6)]);
    };
    // Sets a property of the operation, and tells the bench.
    const auto set_text = [&](Object* o, const char* name, const std::string& value) {
        str_set(*reinterpret_cast<ScriptArray*>(at(o, name)), value);
        std::printf("set\t%s\ttext\t'%s\n", name, value.c_str());
    };
    const auto set_int = [&](Object* o, const char* name, int32_t value) {
        std::memcpy(at(o, name), &value, sizeof value);
        std::printf("set\t%s\tint\t%d\n", name, value);
    };
    const auto set_name = [&](Object* o, const char* name, const char* value) {
        world.set_name(o, name, names().make(value));
        std::printf("set\t%s\tname\t%s\n", name, value);
    };
    const auto set_flag = [&](Object* o, const char* name, bool on) {
        world.set_bool(o, name, on);
        std::printf("set\t%s\tflag\t%d\n", name, int(on));
    };
    const auto told_text = [&](Object* o, const char* name) {
        std::printf("is\t%s\ttext\t'%s\n", name, ui::get_text(o, name).c_str());
    };
    const auto told_int = [&](Object* o, const char* name) { std::printf("is\t%s\tint\t%d\n", name, ui::get_int(o, name)); };

    auto* store = made("Engine.UIDataStore_OnlineStats");
    auto* maps = made("TdGame.UIDataStore_TdGameData");
    ui::provider(maps).initialize(runtime, maps);
    runtime.stores = made("Engine.DataStoreClient");
    ui::add_store(runtime, runtime.stores, store, nullptr);
    ui::add_store(runtime, runtime.stores, maps, nullptr);
    const std::string fake_tag = names().str(world.get_name(store, "Tag")), map_tag = names().str(world.get_name(maps, "Tag"));
    std::printf("tag\t%s\n", fake_tag.c_str());
    int32_t all_maps = 0;
    for (std::string file; !(file = ui::map_text(maps, all_maps, "Filename")).empty(); ++all_maps) {
        std::printf("map\t'%s\t'%s\n", file.c_str(), ui::map_text(maps, all_maps, "MapName").c_str());
        ui::set_int(maps, "CurrentMapForCheckpoints", all_maps);
        for (int32_t i = 0; i < ui::checkpoint_count(maps, all_maps); ++i) {
            std::printf("checkpoint");
            for (const char* name : {"FriendlyName", "Description", "CheckpointName", "CheckpointImageMarkup"})
                std::printf("\t'%s", ui::checkpoint_text(maps, i, name).c_str());
            std::printf("\n");
        }
    }
    runtime.impl().probe = [&](Object* o, const std::string& what, bool*) {
        if (what.rfind("On", 0) == 0) std::printf("call\tscript\t%d\t%s\n", who(o), what.c_str());
        return what.rfind("Get", 0) != 0;
    };

    const char* const kinds[] = {"Engine.UIScene", "Engine.UISlider", "Engine.UILabel", "Engine.UIPanel", "TdGame.UITdOptionButton"};
    const char* const types[] = {"Engine.UIAction_GetDatafieldValue", "Engine.UIAction_SetDatafieldValue",
                                 "Engine.UIAction_PublishValue", "TdGame.UIAction_TdGetCheckpointData",
                                 "TdGame.UIAction_TdGetMapData", "TdGame.UIAction_TdGetOptionButtonIndex",
                                 "TdGame.UIAction_TdGetOptionButtonCellValue"};
    // The variables behind an operation: random links, some with a variable of another kind, or none.
    struct Tied {
        const char *type, *property, *kind;
    };
    const Tied tied[] = {{"TdGame.UIAction_TdGetCheckpointData", "CheckpointIndex", "int"},
                         {"TdGame.UIAction_TdGetCheckpointData", "CheckpointName", "text"},
                         {"Engine.UIAction_ActivateLevelEvent", "EventName", "name"},
                         {"Engine.UIAction_ActivateState", "TargetState", "object"},
                         {"Engine.UIAction_ActivateState", "Targets", "objects"}};
    const auto links = [&] {
        number.clear();
        const uint32_t pick = dice(5);
        auto* op = made(tied[pick].type);
        std::printf("tied\t%s\n", names().str(op->cls->name).c_str());
        std::vector<Object*> things = {nullptr};
        for (const char* type : {"Engine.UIState_Focused", "Engine.UIState_Enabled", "Engine.UILabel"}) {
            things.push_back(made(type));
            number[things.back()] = int(things.size()) - 1;
        }
        const char* const kinds[] = {"Int", "String", "Name", "Object", "Union", "ObjectList", "Float", "Bool", "Player"};
        const char* const words[] = {"", "0", "1", "true", "No", "12", "-7", "3.25", "12abc", "abc", "-0.5e1"};
        const uint32_t own = pick == 0 ? 0 : pick < 3 ? pick : 3;
        const auto list = apt::property(op, "VariableLinks");
        auto& array = *reinterpret_cast<ScriptArray*>(at(op, "VariableLinks"));
        array_resize(array, 0, prop_element_stride(prop_inner(list.property)));
        array_resize(array, 1 + int32_t(dice(3)), prop_element_stride(prop_inner(list.property)));
        std::vector<std::pair<Object*, uint32_t>> variables;
        for (int32_t i = 0; i < array.num; ++i) {
            const auto link = apt::property(op, "VariableLinks").element(i);
            const char* text = dice(2) ? "First" : "Second";
            const Name name = names().make(dice(5) ? tied[pick].property : "None");
            str_set(*reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(link.field("LinkDesc").data)), text);
            std::memcpy(const_cast<uint8_t*>(link.field("PropertyName").data), &name, sizeof name);
            auto& held_by = *reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(link.field("LinkedVariables").data));
            array_resize(held_by, int32_t(dice(4)), sizeof(Object*));
            const char* expected = kinds[dice(6) ? own : pick > 2 && dice(2) ? 5 : dice(9)];
            const Object* type = linker.find_class(std::string("Engine.SeqVar_") + expected);
            std::memcpy(const_cast<uint8_t*>(link.field("ExpectedType").data), &type, sizeof type);
            std::printf("link\t%s\t%s\t%s", text, names().str(name).c_str(), expected);
            for (int32_t k = 0; k < held_by.num; ++k) {
                Object* variable = nullptr;
                if (dice(8)) {
                    const uint32_t kind = dice(4) ? own : dice(6);
                    variable = made((std::string("Engine.SeqVar_") + kinds[kind]).c_str());
                    variables.push_back({variable, kind});
                    std::printf("\t%s", kinds[kind]);
                } else {
                    std::printf("\t-");
                }
                static_cast<Object**>(held_by.data)[k] = variable;
            }
            std::printf("\n");
        }
        const auto names_one = [&](const std::string& text) {
            for (const auto* one : things)
                if (one && one->path() == text) return true;
            return false;
        };
        const auto told = [&](const char* when) {
            std::printf("%s", when);
            for (const auto& one : variables)
                if (one.second == 0) std::printf("\t%d", ui::get_int(one.first, "IntValue"));
                else if (one.second == 1) std::printf("\t'%s", ui::get_text(one.first, "StrValue").c_str());
                else if (one.second == 2) std::printf("\t%s", names().str(world.get_name(one.first, "NameValue")).c_str());
                else if (one.second == 3) std::printf("\t%d", who(world.get_object(one.first, "ObjValue")));
                else if (one.second == 4) {
                    const Object* held = world.get_object(one.first, "ObjectValue");
                    const std::string text = ui::get_text(one.first, "StringValue");
                    std::printf("\t%d|%d|%u|%d|%s", ui::get_int(one.first, "IntValue"), ui::get_int(one.first, "BoolValue"),
                                bits(world.get_float(one.first, "FloatValue")), who(held),
                                names_one(text) ? "path" : text.c_str());
                } else {
                    const auto held = apt::property(one.first, "ObjList").array();
                    std::printf("\t");
                    for (int32_t k = 0; k < held.num; ++k) std::printf("%d ", who(static_cast<Object**>(held.data)[k]));
                }
            std::printf("\n");
        };
        const auto fill = [&] {
            for (const auto& one : variables)
                if (one.second == 0) ui::set_int(one.first, "IntValue", int32_t(dice(50)) - 10);
                else if (one.second == 1) ui::set_text(one.first, "StrValue", text());
                else if (one.second == 2) world.set_name(one.first, "NameValue", names().make(dice(2) ? "Red" : "Blue"));
                else if (one.second == 3) world.set_object(one.first, "ObjValue", things[dice(4)]);
                else if (one.second == 4) {
                    ui::set_int(one.first, "IntValue", int32_t(dice(50)) - 10), ui::set_int(one.first, "BoolValue", int32_t(dice(2)));
                    world.set_float(one.first, "FloatValue", float(int32_t(dice(400)) - 100) / 8);
                    ui::set_text(one.first, "StringValue", words[dice(11)]);
                    world.set_object(one.first, "ObjectValue", things[dice(4)]);
                } else {
                    std::vector<Object*> all;
                    for (uint32_t i = dice(4); i > 0; --i) all.push_back(things[dice(4)]);
                    objects(one.first, "ObjList", all);
                }
        };
        const auto change = [&] {
            const char* name = tied[pick].property;
            if (pick == 0) set_int(op, name, int32_t(dice(9)));
            if (pick == 1) set_text(op, name, dice(2) ? words[dice(11)] : text());
            if (pick == 2) set_name(op, name, dice(2) ? "Green" : "None");
            if (pick < 3) return;
            std::vector<Object*> all;
            for (uint32_t i = pick == 3 ? 1 : dice(4); i > 0; --i) all.push_back(things[dice(4)]);
            if (pick == 3) world.set_object(op, name, all[0]);
            else objects(op, name, all);
            std::printf("set\t%s\t%s", name, tied[pick].kind);
            for (auto* o : all) std::printf("\t%d", who(o));
            std::printf("\n");
        };
        fill();
        told("variables");
        change();
        std::printf("read\n");
        ui::read_variables(op);
        const char* name = tied[pick].property;
        if (pick == 0) told_int(op, name);
        if (pick == 1) told_text(op, name);
        if (pick == 2) std::printf("is\t%s\tname\t%s\n", name, names().str(world.get_name(op, name)).c_str());
        if (pick == 3) std::printf("is\t%s\tobject\t%d\n", name, who(world.get_object(op, name)));
        if (pick == 4) {
            std::printf("is\t%s\tobjects", name);
            const auto now = apt::property(op, name).array();
            for (int32_t i = 0; i < now.num; ++i) std::printf("\t%d", who(static_cast<Object**>(now.data)[i]));
            std::printf("\n");
        }
        change();
        std::printf("write\n");
        ui::write_variables(op);
        told("now");
    };
    for (int n = 0; n < count; ++n) links();

    for (int n = 0; n < count; ++n) {
        number.clear();
        std::printf("round\n");
        // A scene with some widgets, each in the scene or in a panel before it.
        std::vector<Object*> nodes;
        std::map<Object*, std::vector<Object*>> children;
        const int size = 4 + int(dice(5));
        for (int i = 0; i < size; ++i) {
            const uint32_t kind = i ? 1 + dice(4) : 0;
            auto* o = made(kinds[kind]);
            auto* parent = i ? nodes[dice(uint32_t(i))] : nullptr;
            if (parent && !parent->is_a(linker.find_class("Engine.UIPanel"))) parent = nodes[0];
            number[o] = i;
            nodes.push_back(o);
            if (i) {
                children[parent].push_back(o);
                world.set_object(o, "OwnerScene", nodes[0]);
                world.set_object(o, "Owner", parent == nodes[0] ? nullptr : parent);
            }
            std::printf("node\t%s\t%d\n", names().str(o->cls->name).c_str(), who(parent));
        }
        for (const auto& row : children) objects(row.first, "Children", row.second);
        auto* image = made("Engine.Surface");
        number[image] = 100;

        const uint32_t type = dice(7);
        auto* owner = nodes[dice(uint32_t(size))];
        auto* sequence = made("Engine.UISequence", owner);
        auto* op = made(types[type], sequence);
        world.set_object(op, "ParentSequence", sequence);
        std::printf("op\t%s\t%d\n", names().str(op->cls->name).c_str(), who(owner));
        set_flag(op, "bCallHandler", dice(3) == 0);
        set_flag(op, "bAutoTargetOwner", dice(2) != 0);
        set_name(op, "HandlerName", "OnSomething");
        const auto outputs = apt::property(op, "OutputLinks");
        array_resize(*reinterpret_cast<ScriptArray*>(at(op, "OutputLinks")), 5, prop_element_stride(prop_inner(outputs.property)));
        std::printf("outputs");
        for (int32_t i = 0; i < 5; ++i) {
            const auto off = apt::property(op, "OutputLinks").element(i).field("bDisabled");
            bool_set(off.property, const_cast<uint8_t*>(off.data), dice(8) == 0);
            std::printf("\t%d", int(off.flag()));
        }
        std::printf("\n");
        array_resize(*reinterpret_cast<ScriptArray*>(at(op, "VariableLinks")), 0,
                     prop_element_stride(prop_inner(apt::property(op, "VariableLinks").property)));
        std::vector<Object*> targets;
        for (uint32_t i = dice(4); i > 0; --i) targets.push_back(dice(5) ? nodes[dice(uint32_t(size))] : nullptr);
        objects(op, "Targets", targets);
        std::printf("targets");
        for (auto* target : targets) std::printf("\t%d", who(target));
        std::printf("\n");

        known = dice(4) != 0;
        held = {};
        const auto random_value = [&] {
            FieldValue v;
            v.text = text();
            if (dice(2)) v.image = image;
            for (uint32_t i = dice(4); i > 0; --i) v.rows.push_back(int32_t(dice(20)));
            if (dice(2)) {
                v.current = float(dice(100)) / 100.f, v.maximum = float(1 + dice(3)), v.nudge = float(dice(2)) / 8.f;
                v.whole_numbers = dice(2) != 0;
            } else if (dice(3) == 0) {
                v.whole_numbers = true;
            }
            return v;
        };
        held = random_value();
        choice[0] = int(dice(5)) - 1, choice[1] = int(dice(9)) - 1;
        std::printf("held\t%d\t%s\nchoice\t%d\t%d\n", int(known), line_of(held).c_str(), choice[0], choice[1]);
        const auto told_value = [&](const std::string& start, bool rows) {
            told_text(op, (start + "StringValue").c_str());
            std::printf("is\t%sImageValue\tobject\t%d\n", start.c_str(), who(apt::property(op, (start + "ImageValue").c_str()).object()));
            std::printf("is\t%sRangeValue\trange", start.c_str());
            const auto range = apt::property(op, (start + "RangeValue").c_str());
            for (const char* part : {"CurrentValue", "MinValue", "MaxValue", "NudgeValue"})
                std::printf("\t%u", bits(range.field(part).as<float>(PropKind::Float)));
            std::printf("\t%d\n", int(range.field("bIntRange").flag()));
            if (!rows) return;
            std::printf("is\t%sArrayValue\trows", start.c_str());
            const auto list = apt::property(op, (start + "ArrayValue").c_str()).array();
            for (int32_t i = 0; i < list.num; ++i) std::printf("\t%d", static_cast<const int32_t*>(list.data)[i]);
            std::printf("\n");
        };
        if (type < 2) {
            const std::string good = "<" + fake_tag + ":Field>";
            const std::string odd[] = {"", "words", "words" + good, good + "words", good + good, "<" + fake_tag + ":Field", "<Nobody:Field>",
                                       "<" + fake_tag + ">", "<:Field>", "<" + fake_tag + ":>", "<" + fake_tag + ":Field;1.Name>"};
            set_text(op, "DataFieldMarkupString", dice(3) ? good : odd[dice(11)]);
            auto* scene = dice(3) ? nullptr : nodes[0];
            world.set_object(op, "TargetScene", scene);
            std::printf("set\tTargetScene\tobject\t%d\n", who(scene));
        }
        if (type == 1) {
            const auto v = random_value();
            set_text(op, "DataFieldStringValue", v.text);
            world.set_object(op, "DataFieldImageValue", v.image);
            std::printf("set\tDataFieldImageValue\tobject\t%d\n", who(v.image));
            const auto range = apt::property(op, "DataFieldRangeValue");
            const float parts[] = {v.current, v.minimum, v.maximum, v.nudge};
            std::memcpy(at(op, "DataFieldRangeValue"), parts, sizeof parts);
            const auto whole = range.field("bIntRange");
            bool_set(whole.property, const_cast<uint8_t*>(whole.data), v.whole_numbers);
            std::printf("set\tDataFieldRangeValue\trange\t%u\t%u\t%u\t%u\t%d\n", bits(parts[0]), bits(parts[1]), bits(parts[2]),
                        bits(parts[3]), int(v.whole_numbers));
            auto& rows = *reinterpret_cast<ScriptArray*>(at(op, "DataFieldArrayValue"));
            array_resize(rows, int32_t(v.rows.size()), sizeof(int32_t));
            std::printf("set\tDataFieldArrayValue\trows");
            for (size_t i = 0; i < v.rows.size(); ++i) {
                static_cast<int32_t*>(rows.data)[i] = v.rows[i];
                std::printf("\t%d", v.rows[i]);
            }
            std::printf("\n");
            set_flag(op, "bCommitValueImmediately", dice(2) != 0);
        }
        if (type == 2) set_int(op, "BindingIndex", int32_t(dice(4)) - 1);
        if (type == 3 || type == 4) {
            const auto* tag = dice(6) ? map_tag.c_str() : dice(2) ? fake_tag.c_str() : "Nobody";
            set_name(op, "ResourceDataStoreName", tag);
            std::printf("store\t%d\n", tag == map_tag ? 1 : tag == fake_tag ? 0 : -1);
            const int32_t current = int32_t(dice(uint32_t(all_maps + 2))) - 1;
            ui::set_int(maps, "CurrentMapForCheckpoints", current);
            std::printf("current\t%d\n", current);
            if (type == 3) set_int(op, "CheckpointIndex", int32_t(dice(9)) - 1);
            else set_int(op, "MapIndex", int32_t(dice(uint32_t(all_maps + 2))) - 1);
        }
        if (type == 6) {
            set_int(op, "CollectionIndex", dice(2) ? int32_t(dice(6)) : -1);
            set_name(op, "CellFieldName", dice(5) ? "FriendlyName" : "None");
            std::printf("sources");
            for (auto* node : nodes)
                if (node->is_a(linker.find_class(kinds[4]))) {
                    const auto source = apt::property(node, "DataSource");
                    auto* from = dice(5) ? store : nullptr;
                    const Name field = names().make("TdMaps");
                    std::memcpy(const_cast<uint8_t*>(source.field("ResolvedDataStore").data), &from, sizeof from);
                    std::memcpy(const_cast<uint8_t*>(source.field("DataStoreField").data), &field, sizeof field);
                    std::printf("\t%d\t%d", who(node), int(from != nullptr));
                }
            std::printf("\n");
        }

        std::printf("run\n");
        ui::action_ops(runtime, op).activated(runtime, op);
        std::printf("done\n");
        std::printf("impulses");
        for (int32_t i = 0; i < 5; ++i)
            std::printf("\t%d", int(apt::property(op, "OutputLinks").element(i).field("bHasImpulse").flag()));
        std::printf("\nis\tTargets\tobjects");
        const auto now = apt::property(op, "Targets").array();
        for (int32_t i = 0; i < now.num; ++i) std::printf("\t%d", who(static_cast<Object**>(now.data)[i]));
        std::printf("\n");
        if (type < 2) std::printf("is\tTargetScene\tobject\t%d\n", who(apt::property(op, "TargetScene").object()));
        if (type == 0) told_value("DataField", true);
        if (type == 3)
            for (const char* name : {"FriendlyName", "Description", "CheckpointName", "ImageMarkup"}) told_text(op, name);
        if (type == 4) {
            for (const char* name : {"Filename", "FriendlyName", "Description", "MapName", "ImageMarkup"}) told_text(op, name);
            told_int(op, "NumCheckPoints");
        }
        if (type == 5) told_int(op, "CurrentIndex"), told_int(op, "CurrentListIndex");
        if (type == 6) told_value("CellField", false);
    }
    // Is this map the one of the menus, and is a level on its way?
    const char* const parts[] = {"TdMainMenu", "tdmainmenu", "edge_p", "a.b", "", "Maps", "..", "x"};
    const char* const joints[] = {"/", "\\", ".", ".me1"};
    const auto path = [&] {
        std::string out = parts[dice(8)];
        for (uint32_t left = dice(4); left; --left) out += std::string(joints[dice(4)]) + parts[dice(8)];
        return out;
    };
    auto* level = made("Engine.LevelStreaming");
    for (int i = 0; i < count; ++i) {
        const std::string menu = path(), map = dice(2) ? path() : parts[dice(4)] + std::string(dice(2) ? ".me1" : "");
        std::printf("opened\t'%s\t'%s\nsame\t%d\n", map.c_str(), menu.c_str(), ui::same_map(map, menu));
        std::printf("level");
        for (const char* name : {"bIsVisible", "bHasLoadRequestPending", "bHasUnloadRequestPending", "bShouldBeLoaded", "bShouldBeVisible"}) {
            world.set_bool(level, name, dice(2) != 0);
            std::printf("\t%d", world.get_bool(level, name));
        }
        std::printf("\ncoming\t%d\n", me_level_on_its_way(world, level));
    }
    // What an event writes in its variables.
    for (int n = 0; n < count; ++n) {
        number.clear();
        const char* const events[] = {"Engine.UIEvent", "Engine.UIEvent_OnEnterState", "TdGame.UIEvent_TdOptionChanged"};
        auto* event = made(events[dice(3)]);
        const char* const activators[] = {"Engine.UIState_Focused", "Engine.UILabel"};
        const uint32_t which = dice(3);
        auto* activator = which < 2 ? made(activators[which]) : nullptr;
        if (activator) number[activator] = 1;
        world.set_object(event, "EventActivator", activator);
        auto* owner = dice(4) ? made("Engine.UILabel") : nullptr;
        world.set_object(event, "EventOwner", owner);
        std::printf("owner\t%d\n", owner != nullptr);
        std::printf("event\t%s\t%s", names().str(event->cls->name).c_str(), activator ? activators[which] + 7 : "-");
        for (const char* name : {"PlayerIndex", "CurrentIndex", "PreviousIndex"}) {
            ui::set_number(event, name, int32_t(dice(30)) - 5);
            std::printf("\t%d", ui::get_int(event, name));
        }
        const char* const texts[] = {"Activator", "Player Index", "Gamepad Id", "State", "Old Index", "New Index", "Other"};
        array_resize(*reinterpret_cast<ScriptArray*>(at(event, "VariableLinks")), 5,
                     prop_element_stride(prop_inner(apt::property(event, "VariableLinks").property)));
        std::vector<Object*> variables;
        for (int32_t i = 0; i < 5; ++i) {
            const auto link = apt::property(event, "VariableLinks").element(i);
            const uint32_t text = dice(7);
            auto* variable = made(dice(6) == 0 ? (text % 3 ? "Engine.SeqVar_Object" : "Engine.SeqVar_Int")
                                               : (text % 3 ? "Engine.SeqVar_Int" : "Engine.SeqVar_Object"));
            const Object* type = variable->cls;
            str_set(*reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(link.field("LinkDesc").data)), texts[text]);
            std::memcpy(const_cast<uint8_t*>(link.field("ExpectedType").data), &type, sizeof type);
            auto& held_by = *reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(link.field("LinkedVariables").data));
            array_resize(held_by, 1, sizeof(Object*));
            static_cast<Object**>(held_by.data)[0] = variable;
            variables.push_back(variable);
            std::printf("\t%s\t%s", texts[text], names().str(variable->cls->name).c_str());
        }
        ui::event_variables(runtime, event);
        std::printf("\nheld by");
        for (auto* variable : variables)
            if (apt::is_a(variable, "SeqVar_Int")) std::printf("\t%d", ui::get_int(variable, "IntValue"));
            else std::printf("\t%d", who(world.get_object(variable, "ObjValue")));
        std::printf("\n");
    }
    // The times of the time trials, and the films that a scene starts.
    for (int i = 0; i < count; ++i) {
        const float t = float(int32_t(dice(2000000)) - 200000) / float(1 + dice(999));
        std::printf("time\t%u\t%s\n", bits(t), ui::time_text(t).c_str());
        char seconds[32];
        std::snprintf(seconds, sizeof seconds, i % 3 ? "%.3f" : "%g", double(t));
        std::printf("written time\t%s\t%s\n", seconds, ui::time_text(float(std::strtod(seconds, nullptr))).c_str());
    }
    struct Films : BinkMovieBackend {
        bool on = false;
        std::string heard;
        bool start(const std::string& name) override { return heard += " start:" + name, true; }
        bool playing() override { return on; }
        void stop() override { heard += " stop"; }
    } films;
    {
        runtime.interaction = made("TdGame.TdUIInteraction");
        runtime.impl().probe = [&](Object* o, const std::string& what, bool*) {
            if (o == runtime.interaction)
                films.heard += " " + what + (runtime.impl().given && int((*runtime.impl().given)[0].number) ? ":1" : ":0");
            return true;
        };
        for (int i = 0; i < count; ++i) {
            const bool start_screen = dice(2) != 0;
            auto* scene = made(start_screen ? "TdGame.TdUIScene_Start" : "TdGame.TdUIScene");
            if (start_screen) world.set_float(scene, "TimeElapsed", 3.f);
            runtime.films = dice(6) ? &films : nullptr;
            std::printf("films\t%d\t%d\n", start_screen, runtime.films != nullptr);
            for (int step = 0; step < 8; ++step) {
                const uint32_t what = dice(start_screen ? 2 : 3);
                const std::string name = text();
                const bool block = dice(2) != 0;
                films.on = dice(2) != 0;
                films.heard.clear();
                if (what == 0) ui::start_film(runtime, scene, name, block);
                if (what == 1) ui::stop_film(runtime, scene);
                if (what == 2) ui::tick_game_scene(runtime, scene, true, 0.f);
                std::printf("film\t%u\t'%s\t%d\t%d\nfilmed\t'%s\t%d\t%d\t%u\t%s\n", what, name.c_str(), block, films.on,
                            films.heard.c_str(), world.get_bool(scene, "bCurrentlyPlayingMovie"),
                            world.get_bool(scene, "bIsBlockingInputDuringMovie"),
                            start_screen ? bits(world.get_float(scene, "TimeElapsed")) : 0,
                            str_get(*reinterpret_cast<const ScriptArray*>(apt::property(scene, "CurrentPlayingMovieName").data)).c_str());
            }
        }
    }
    runtime.films = &films;
    films.on = true;
    std::printf("attract\t%s\n",
                str_get(*reinterpret_cast<const ScriptArray*>(apt::property(made("TdGame.TdUIScene_Start"), "MovieName").data)).c_str());
    // The names that go up at the end: random blocks, some parts for one machine only.
    for (int i = 0; i < count / 4; ++i) {
        std::map<std::string, std::string> table;
        ui::Credits c;
        c.count = 1 + int32_t(dice(9)), c.most = 1 + int32_t(dice(6));
        c.speed = float(1 + dice(40)) / 3.f, c.last = dice(2) != 0;
        const auto set = [&](const std::string& key, const std::string& value) { table[key] = value; };
        const char* const words[] = {"", "Lead Team", "x", "<PC>", "<PS3>only", "a<PC>after", "a < b", "Someone Long Named"};
        for (int32_t b = 0; b < c.count; ++b) {
            const std::string block = "Block" + std::to_string(b);
            const uint32_t parts = dice(4);
            set(block + "Header", words[dice(3)]), set(block + "SubBlocks", std::to_string(parts));
            for (uint32_t p = 0; p < parts; ++p) {
                const std::string part = block + "SubBlock" + std::to_string(p);
                const uint32_t names = dice(5);
                set(part + "Header", words[dice(8)]), set(part + "Names", std::to_string(names));
                for (uint32_t n = 0; n < names; ++n) set(part + "Name" + std::to_string(n), words[dice(8)]);
            }
        }
        const float place[4] = {float(dice(400)) / 3.f, float(300 + dice(700)) / 1.5f, float(200 + dice(1000)) / 1.7f,
                                float(200 + dice(600)) / 1.3f};
        float now = float(dice(1000)) / 7.f;
        std::printf("credits\t%d\t%d\t%u\t%d\t%u\t%u\t%u\t%u\t%u", c.count, c.most, bits(c.speed), c.last, bits(place[0]),
                    bits(place[1]), bits(place[2]), bits(place[3]), bits(now));
        for (const auto& row : table) std::printf("\t%s=%s", row.first.c_str(), row.second.c_str());
        std::string drawn;
        c.text = [&](const std::string& key) { return table[key]; };
        c.measure = [](ui::Credits::Kind font, const std::string& line) {
            return ui::Extent{float(line.size()) * 6.5f + float(font), line.empty() ? 0.f : 10.f + 3.f * float(font)};
        };
        c.draw = [&](ui::Credits::Kind font, float x, float y, const std::string& line) {
            if (!line.empty())
                drawn += " " + std::to_string(int(font)) + ":" + std::to_string(bits(x)) + ":" + std::to_string(bits(y)) + ":" + line;
        };
        c.read();
        c.start = now;
        const auto told = [&](bool over) {
            std::printf("\ncredited\t%d\t%d\t%u\t%u\t%zu\t'%s", over, c.offset, bits(c.start), bits(c.shift), c.blocks.size(),
                        drawn.c_str());
        };
        told(false);
        for (int step = 0; step < 60; ++step) {
            now += float(dice(200)) / 60.f;
            drawn.clear();
            std::printf("\nroll\t%u", bits(now));
            const bool over = c.show(now, place[0], place[1], place[2], place[3]);
            told(over);
        }
        std::printf("\n");
    }
    // What some scenes add to their tick.
    runtime.client = made("TdGame.TdGameUISceneClient");
    std::string heard;
    runtime.impl().probe = [&](Object*, const std::string& what, bool*) {
        if (what == "SetVisibility" || what == "Tick") heard += " " + what;
        return true;
    };
    const char* const scenes[] = {"TdUIScene_Start", "TdUIScene_SupersMessage", "TdUIScene_TutorialHUDMessage", "TdUIScene", "TdUIScene_MainMenu"};
    const char* const times[] = {"Opacity", "TimeElapsed", "TimeElapsedInScene", "TimeTillAttractMovie", "TimeTillStartButton", "Duration"};
    const char* const flags[] = {"bSkippedfirstTick", "bBlockAttractMode", "bCurrentlyPlayingMovie", "bAutoClose"};
    for (int i = 0; i < count; ++i) {
        const char* kind = scenes[dice(5)];
        auto* scene = made((std::string("TdGame.") + kind).c_str());
        auto* other = made("TdGame.TdUIScene");
        const bool top = dice(4) != 0;
        world.set_bool(other, "bPauseGameWhileActive", dice(4) == 0);
        const auto has = [&](const char* name) { return apt::property(scene, name).data != nullptr; };
        for (const char* name : times)
            if (has(name)) world.set_float(scene, name, float(dice(24)) / 8.f);
        for (const char* name : flags)
            if (has(name)) world.set_bool(scene, name, dice(3) != 0);
        if (has("PressStartLabel")) world.set_object(scene, "PressStartLabel", made("Engine.UILabel"));
        world.set_bool(scene, "bPauseGameWhileActive", dice(5) == 0);
        const auto told = [&] {
            for (const char* name : times)
                if (has(name)) std::printf("\t%s\t%u", name, bits(world.get_float(scene, name)));
            for (const char* name : flags)
                if (has(name)) std::printf("\t%s\t%d", name, world.get_bool(scene, name));
        };
        objects(runtime.client, "ActiveScenes", top ? std::vector<Object*>{other, scene} : std::vector<Object*>{scene, other});
        const float dt = float(1 + dice(16)) / 16.f;
        std::printf("scene\t%s\t%d\t%d\t%d\t%u", kind, top, world.get_bool(scene, "bPauseGameWhileActive"),
                    world.get_bool(other, "bPauseGameWhileActive"), bits(dt));
        told();
        heard.clear(), films.heard.clear();
        ui::tick_game_scene(runtime, scene, top, dt);
        bool open = false;
        const auto left = apt::property(runtime.client, "ActiveScenes").array();
        for (int32_t k = 0; k < left.num; ++k) open |= static_cast<Object**>(left.data)[k] == scene;
        std::printf("\nafter\t%d%s%s", open, films.heard.c_str(), heard.c_str());
        told();
        std::printf("\n");
    }
    return 0;
}

}  // namespace amr
