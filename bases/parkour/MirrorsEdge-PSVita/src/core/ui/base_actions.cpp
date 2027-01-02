// The operations of the menus that touch the settings, the list of chapters and the start of a game.
// The packages tie nothing to CellFieldMarkup, so TdGetOptionButtonCellValue leaves it empty.
#include "core/ui/base.h"
#include "core/ui/data.h"
#include "core/ui/text_property.h"
#include "core/ui/widget_markup.h"

namespace amr::ui {
namespace {

uint8_t* writable(const apt::Value& value) { return const_cast<uint8_t*>(value.data); }
int32_t number_of(const Object* o, const char* name) { return apt::property(o, name).as<int32_t>(PropKind::Int); }

const std::vector<Object*> targets_of(const Object* op) {
    const auto list = apt::property(op, "Targets").array();
    auto** items = static_cast<Object**>(list.data);
    return std::vector<Object*>(items, items + list.num);
}

int32_t answer(Runtime& r, Object* o, const char* function) {  // a native of the widget without a parameter
    int32_t out = -1;
    r.world.event_parms(o, function, [](Function*, uint8_t*) {}, [&](Function* fn, const uint8_t* parms) {
        for (const auto* p : fn->own_props)
            if (p->pk == PropKind::Int && (p->prop_flags & CPF_ReturnParm)) std::memcpy(&out, parms + p->offset, sizeof out);
    });
    return out;
}

// ---- the values of a data store ----

// 0x00c1ee10
bool has_range(const FieldValue& v) {
    return v.current != 0 || v.minimum != 0 || v.maximum != 0 || v.nudge != 0 || v.whole_numbers;
}

void put_value(Runtime& r, Object* op, const std::string& start, const FieldValue& value) {
    set_text(op, (start + "StringValue").c_str(), value.text);
    r.world.set_object(op, (start + "ImageValue").c_str(), value.image);
    const auto range = property_named(op, start + "RangeValue");
    const std::pair<const char*, float> parts[] = {{"CurrentValue", value.current}, {"MinValue", value.minimum},
                                                   {"MaxValue", value.maximum}, {"NudgeValue", value.nudge}};
    for (const auto& part : parts)
        if (const auto to = range.field(part.first); to.data) std::memcpy(writable(to), &part.second, sizeof(float));
    if (const auto to = range.field("bIntRange"); to.data) bool_set(to.property, writable(to), value.whole_numbers);
}

// 0x00e617a0 up to the store. The text has to be one markup and nothing else.
Object* scene_of_field(Runtime& r, Object* op) {
    const std::string text = get_text(op, "DataFieldMarkupString");
    if (text.empty()) return nullptr;
    const auto pieces = chunks(std::u16string(text.begin(), text.end()), false);  // only its marks count here
    const bool one = pieces.size() == 1 && pieces[0].markup && pieces[0].usable();
    if (auto* scene = apt::property(op, "TargetScene").object()) return one ? scene : nullptr;
    for (auto* target : targets_of(op)) {
        if (!is_widget(r, target) && !(target && target->is_a(r.impl().scene_type))) continue;
        auto* scene = scene_of(r, target);
        r.world.set_object(op, "TargetScene", scene);
        return one ? scene : nullptr;
    }
    return nullptr;
}

// UIAction_GetDatafieldValue 0x00e6dc00
void get_field(Runtime& r, Object* op) {
    action_activated(r, op);
    FieldValue value;
    auto* scene = scene_of_field(r, op);
    if (!scene || !r.read(get_text(op, "DataFieldMarkupString"), scene, value)) return raise_output(op, 0);
    put_value(r, op, "DataField", value);
    const auto rows = apt::property(op, "DataFieldArrayValue");
    auto& list = *reinterpret_cast<ScriptArray*>(writable(rows));
    array_resize(list, int32_t(value.rows.size()), sizeof(int32_t));
    if (!value.rows.empty()) std::memcpy(list.data, value.rows.data(), value.rows.size() * sizeof(int32_t));
    if (!value.text.empty()) raise_output(op, 1);
    if (value.image) raise_output(op, 2);
    if (!value.rows.empty()) raise_output(op, 3);
    if (has_range(value)) raise_output(op, 4);
}

// UIAction_SetDatafieldValue 0x00e6d9f0. bCommitValueImmediately asks the store to save, UIDataProvider 140, and no
// store of these menus does anything there.
void set_field(Runtime& r, Object* op) {
    action_activated(r, op);
    FieldValue value;
    const auto range = apt::property(op, "DataFieldRangeValue");
    const auto part = [&](const char* name) { return range.field(name).as<float>(PropKind::Float); };
    value.current = part("CurrentValue"), value.minimum = part("MinValue");
    value.maximum = part("MaxValue"), value.nudge = part("NudgeValue");
    value.whole_numbers = range.field("bIntRange").flag();
    const auto rows = apt::property(op, "DataFieldArrayValue").array();
    if (rows.num) value.rows.assign(static_cast<const int32_t*>(rows.data), static_cast<const int32_t*>(rows.data) + rows.num);
    value.type = has_range(value) ? FieldType::RangeProperty : rows.num > 0 ? FieldType::Collection : FieldType::Property;
    value.text = get_text(op, "DataFieldStringValue");
    value.image = apt::property(op, "DataFieldImageValue").object();
    value.set = true;
    auto* scene = scene_of_field(r, op);
    raise_output(op, scene && r.write(get_text(op, "DataFieldMarkupString"), scene, value) ? 1 : 0);
}

// UIAction_PublishValue 0x00e6d580
void publish(Runtime& r, Object* op) {
    action_activated(r, op);
    for (auto* target : targets_of(op)) {
        if (is_widget(r, target)) {
            if (const auto& ops = r.ops(target); ops.save_value) ops.save_value(r, target, number_of(op, "BindingIndex"));
        } else if (target && target->is_a(r.impl().scene_type)) {
            save_values(r, target);
        }
    }
}

// ---- the start of a game ----

// UIAction_TdCreateGame 0x0127f020
void create_game(Runtime& r, Object* op) {
    const auto* game_scene = r.world.linker().find_class("TdGame.TdUIScene");
    for (int32_t i = apt::property(r.client, "ActiveScenes").array().num - 1; i >= 0; --i) {
        const auto list = apt::property(r.client, "ActiveScenes").array();
        auto* scene = i < list.num ? static_cast<Object**>(list.data)[i] : nullptr;
        if (!scene || !game_scene || !scene->is_a(game_scene)) continue;
        event_call(r, scene, "PreventClose", {});
        r.world.set_bool(scene, "bCloseOnLevelChange", true);
        r.close(scene);
    }
    std::string command = "open takedown_p";
    const auto level = get_text(op, "startLevelName"), checkpoint = get_text(op, "startCheckpointName");
    if (r.world.get_bool(op, "attemptLoad")) command += "?LoadSaveGame=1";
    else command += "?LoadSaveGame=0" + (checkpoint.empty() ? "" : "?StartFromCheckpoint=" + checkpoint);
    if (!level.empty()) command += "?LoadMap=" + level;
    set_text(op, "ExecCmd", command + "?quiet");
    r.world.set_bool(op, "done", true);
    r.world.set_bool(op, "Success", true);
}
// 0x0127f220: once no scene is left
bool game_created(Runtime& r, Object* op, float) {
    if (apt::property(r.client, "ActiveScenes").array().num || !r.world.get_bool(op, "done")) return false;
    const bool good = r.world.get_bool(op, "Success");
    if (good) {
        const auto command = get_text(op, "ExecCmd");
        if (r.command) r.command(command);
        else r.vm.log().push_back("interface: nobody runs the command " + command);
    }
    raise_output(op, good ? 1 : 0);
    return true;
}

// ---- the chapters ----

Object* maps_of(Runtime& r, Object* op) {
    auto* store = r.stores ? find_store(r.stores, names().str(r.world.get_name(op, "ResourceDataStoreName"))) : nullptr;
    const auto* type = r.world.linker().find_class("TdGame.UIDataStore_TdGameData");
    return store && type && store->is_a(type) && owner_of_sequence(r, op) ? store : nullptr;
}
// UIAction_TdGetCheckpointData 0x0127fc60
void get_checkpoint(Runtime& r, Object* op) {
    auto* store = maps_of(r, op);
    if (!store) return;
    const int32_t index = number_of(op, "CheckpointIndex");
    for (const char* name : {"FriendlyName", "Description", "CheckpointName"}) set_text(op, name, checkpoint_text(store, index, name));
    set_text(op, "ImageMarkup", checkpoint_text(store, index, "CheckpointImageMarkup"));
}
// UIAction_TdGetMapData 0x0127fdd0: MapName is the name of the file here
void get_map(Runtime& r, Object* op) {
    auto* store = maps_of(r, op);
    if (!store) return;
    const int32_t map = number_of(op, "MapIndex");
    set_text(op, "Filename", map_text(store, map, "Filename"));
    set_text(op, "FriendlyName", map_text(store, map, "MapName"));
    set_text(op, "Description", "");
    set_text(op, "MapName", map_text(store, map, "Filename"));
    set_text(op, "ImageMarkup", "");
    set_number(op, "NumCheckPoints", checkpoint_count(store, map));
}

// ---- the option buttons ----

const Class* option_type(Runtime& r) { return r.world.linker().find_class("TdGame.UITdOptionButton"); }

// UIAction_TdGetOptionButtonIndex 0x012800b0
void get_choice_index(Runtime& r, Object* op) {
    action_activated(r, op);
    for (auto* target : targets_of(op))
        if (target && target->is_a(option_type(r))) {
            set_number(op, "CurrentIndex", answer(r, target, "GetCurrentIndex"));
            set_number(op, "CurrentListIndex", answer(r, target, "GetCurrentValue"));
            return;
        }
}

bool cell_of(Runtime& r, Object* op, Object* button, FieldValue& out) {
    const auto source = apt::property(button, "DataSource");
    auto* store = source.field("ResolvedDataStore").object();
    const Name tag = r.world.get_name(op, "CellFieldName");
    if (!store) return false;
    int32_t row = number_of(op, "CollectionIndex");
    if (row == -1) row = answer(r, button, "GetCurrentIndex");
    const auto& ops = r.store_ops(store);
    const auto field = names().str(source.field("DataStoreField").as<Name>(PropKind::Name));
    return row != -1 && ops.cell && ops.cell(r, store, field, row, tag, out);
}
// UIAction_TdGetOptionButtonCellValue 0x01280c80, behind the one for lists, 0x00e6dfc0, which never finds a list here
// and says so with its output.
void get_cell(Runtime& r, Object* op) {
    action_activated(r, op);
    raise_output(op, 1);
    if (!r.world.get_name(op, "CellFieldName").none())
        for (auto* target : targets_of(op)) {
            if (!target || !target->is_a(option_type(r))) continue;
            FieldValue value;
            if (!cell_of(r, op, target, value)) break;
            put_value(r, op, "CellField", value);
            return raise_output(op, 0);
        }
    raise_output(op, 1);
}

}  // namespace

void add_data_actions(Runtime& r) {
    action_class(r, "Engine.UIAction_GetDatafieldValue", {get_field});
    action_class(r, "Engine.UIAction_SetDatafieldValue", {set_field});
    action_class(r, "Engine.UIAction_PublishValue", {publish});
    action_class(r, "TdGame.UIAction_TdCreateGame", {create_game, game_created});
    action_class(r, "TdGame.UIAction_TdGetCheckpointData", {get_checkpoint});
    action_class(r, "TdGame.UIAction_TdGetMapData", {get_map});
    action_class(r, "TdGame.UIAction_TdGetOptionButtonIndex", {get_choice_index});
    action_class(r, "TdGame.UIAction_TdGetOptionButtonCellValue", {get_cell});
}

}  // namespace amr::ui
