// A provider whose fields the scripts make themselves (UIDynamicFieldProvider), and the two stores that stand in front
// of one: SceneData, and Registry, where the menus write down which pages were open when a game started.
#include <algorithm>
#include <cstring>
#include <unordered_map>

#include "core/ui/data.h"
#include "core/world.h"

namespace amr::ui {
namespace {

// ---- the lists of texts: TMap<field, TMap<cell, texts>> ----

// The cells of a field in the order of the program: the place of one that went is taken by the next that comes.
class Cells {
public:
    std::vector<std::string>* find(Name tag) {
        for (auto& one : slots_)
            if (one.live && one.tag == tag) return &one.texts;
        return nullptr;
    }
    std::vector<std::string>& make(Name tag) {
        if (auto* there = find(tag)) return *there;
        if (free_.empty()) free_.push_back(slots_.size()), slots_.emplace_back();
        auto& one = slots_[free_.back()];
        free_.pop_back();
        one.live = true, one.tag = tag, one.texts.clear();
        return one.texts;
    }
    void remove(Name tag) {
        for (size_t i = 0; i < slots_.size(); ++i)
            if (slots_[i].live && slots_[i].tag == tag) slots_[i].live = false, free_.push_back(i);
    }
    std::vector<Name> tags() const {
        std::vector<Name> out;
        for (const auto& one : slots_)
            if (one.live) out.push_back(one.tag);
        return out;
    }

private:
    struct Slot {
        bool live = false;
        Name tag;
        std::vector<std::string> texts;
    };
    std::vector<Slot> slots_;
    std::vector<size_t> free_;
};
using Lists = std::vector<std::pair<Name, Cells>>;
std::unordered_map<const Object*, Lists>& all_lists(bool persistent) {
    static std::unordered_map<const Object*, Lists> lists[2];
    return lists[persistent];
}
Cells* cells_of(const Object* self, Name field, bool persistent) {
    auto& all = all_lists(persistent);
    const auto it = all.find(self);
    if (field.none() || it == all.end()) return nullptr;
    for (auto& one : it->second)
        if (one.first == field) return &one.second;
    return nullptr;
}
Cells& made_cells(const Object* self, Name field, bool persistent) {
    if (auto* there = cells_of(self, field, persistent)) return *there;
    auto& all = all_lists(persistent)[self];
    all.emplace_back(field, Cells());
    return all.back().second;
}
// Without a cell the field itself names it.
std::vector<std::string>* texts_of(const Object* self, Name field, Name tag, bool persistent) {
    auto* cells = cells_of(self, field, persistent);
    return cells ? cells->find(tag.none() ? field : tag) : nullptr;
}
int32_t place_of(const std::vector<std::string>& texts, const std::string& text) {
    for (size_t i = 0; i < texts.size(); ++i)
        if (same_text(texts[i], text)) return int32_t(i);
    return -1;
}

// ---- the fields: arrays of UIProviderScriptFieldValue ----

const char* list_name(bool persistent) { return persistent ? "PersistentDataFields" : "RuntimeDataFields"; }
ScriptArray& array_at(const apt::Value& value) { return *reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(value.data)); }
int32_t stride_of(const apt::Value& list) { return prop_element_stride(prop_inner(list.property)); }

// 00cb3750
int32_t find_field(const Object* self, Name field, bool persistent) {
    const auto list = apt::property(self, list_name(persistent));
    for (int32_t i = 0; i < list.array().num; ++i)
        if (list.element(i).field("PropertyTag").as<Name>(PropKind::Name) == field) return i;
    return -1;
}
void empty_list(const apt::Value& list) {
    auto& array = array_at(list);
    for (int32_t i = 0; i < array.num; ++i)
        prop_destroy_elem(prop_inner(list.property), static_cast<uint8_t*>(array.data) + i * stride_of(list));
    array_free(array);
}
// 00cc1b20
void start_fields(const Object* self) {
    const auto from = apt::property(self, "PersistentDataFields"), to = apt::property(self, "RuntimeDataFields");
    if (!from.data || !to.data || to.array().num) return;
    array_resize(array_at(to), from.array().num, stride_of(to));
    for (int32_t i = 0; i < from.array().num; ++i)
        prop_copy_elem(prop_inner(to.property), const_cast<uint8_t*>(to.element(i).data), from.element(i).data);
}
// 00cbb9e0
bool add_field(const Object* self, Name field, uint8_t type, bool persistent, int32_t* count) {
    if (field.none()) return false;
    bool any = false;
    for (const bool which : {true, false}) {
        if ((which && !persistent) || find_field(self, field, which) != -1) continue;
        const auto list = apt::property(self, list_name(which));
        const int32_t i = list.array().num;
        array_resize(array_at(list), i + 1, stride_of(list));
        const auto one = list.element(i);
        std::memcpy(const_cast<uint8_t*>(one.field("PropertyTag").data), &field, sizeof field);
        *const_cast<uint8_t*>(one.field("PropertyType").data) = type;
        if (count) *count = i + 1;  // behind the new one, as the program says
        any = true;
    }
    return any;
}
// 00cc6c60
bool remove_field(const Object* self, Name field) {
    const int32_t i = field.none() ? -1 : find_field(self, field, false);
    if (i < 0) return false;
    const auto list = apt::property(self, "RuntimeDataFields");
    auto& array = array_at(list);
    const int32_t stride = stride_of(list);
    auto* at = static_cast<uint8_t*>(array.data) + i * stride;
    prop_destroy_elem(prop_inner(list.property), at);
    std::memmove(at, at + stride, size_t(array.num - i - 1) * size_t(stride));
    std::memset(static_cast<uint8_t*>(array.data) + (array.num - 1) * stride, 0, size_t(stride));
    array_resize(array, array.num - 1, stride);
    return true;
}

// A UIProviderFieldValue in the memory of the scripts.
void put_value(const apt::Value& one, const FieldValue& value) {
    const auto range = one.field("RangeValue"), rows = one.field("ArrayValue"), whole = range.field("bIntRange");
    *const_cast<uint8_t*>(one.field("PropertyType").data) = uint8_t(value.type);
    str_set(array_at(one.field("StringValue")), value.text);
    std::memcpy(const_cast<uint8_t*>(one.field("ImageValue").data), &value.image, sizeof value.image);
    array_resize(array_at(rows), int32_t(value.rows.size()), sizeof(int32_t));
    if (!value.rows.empty()) std::memcpy(array_at(rows).data, value.rows.data(), value.rows.size() * sizeof(int32_t));
    const float parts[] = {value.current, value.minimum, value.maximum, value.nudge};
    const char* const named[] = {"CurrentValue", "MinValue", "MaxValue", "NudgeValue"};
    for (int i = 0; i < 4; ++i) std::memcpy(const_cast<uint8_t*>(range.field(named[i]).data), &parts[i], sizeof parts[i]);
    bool_set(whole.property, const_cast<uint8_t*>(whole.data), value.whole_numbers);
}

class Dynamic : public Provider {
    // 00cb5e70
    void fields(Runtime&, Object* self, std::vector<Field>& out) const override {
        const auto list = apt::property(self, "RuntimeDataFields");
        for (int32_t i = 0; i < list.array().num; ++i) {
            const auto one = list.element(i);
            out.push_back({names().str(one.field("PropertyTag").as<Name>(PropKind::Name)), FieldType(*one.field("PropertyType").data), {}});
        }
    }
    static apt::Value entry(const Object* self, const std::string& field) {
        if (field.empty()) return {};
        return apt::property(self, "RuntimeDataFields").element(find_field(self, names().make(field), false));
    }
    // 00cc2350
    bool get(Runtime&, Object* self, const std::string& field, int32_t, FieldValue& out) const override {
        const auto one = entry(self, field);
        if (!one.data) return false;
        const auto range = one.field("RangeValue"), rows = one.field("ArrayValue");
        out.type = FieldType(*one.field("PropertyType").data);
        out.text = str_get(array_at(one.field("StringValue")));
        out.image = one.field("ImageValue").object();
        const auto* row = static_cast<const int32_t*>(rows.array().data);
        out.rows.assign(row, row + rows.array().num);
        float* const parts[] = {&out.current, &out.minimum, &out.maximum, &out.nudge};
        const char* const named[] = {"CurrentValue", "MinValue", "MaxValue", "NudgeValue"};
        for (int i = 0; i < 4; ++i) *parts[i] = range.field(named[i]).as<float>(PropKind::Float);
        out.whole_numbers = range.field("bIntRange").flag();
        return out.set = true;
    }
    // 00cbbb80
    bool set(Runtime&, Object* self, const std::string& field, int32_t, const FieldValue& value) const override {
        const auto one = entry(self, field);
        if (!one.data) return false;
        put_value(one, value);
        return true;
    }
};

// 00cb1280..., 00cb1340...: a store that hands its questions to such a provider.
class Front : public Provider {
public:
    Front(const char* data, bool adds) : data_(data), adds_(adds) {}

private:
    const char* data_;
    bool adds_;  // a field nobody knows yet is made when it is written, 00cb34f0
    Object* default_provider(Runtime& rt, Object* self) const override { return rt.world.get_object(self, data_); }
    // 00cd7550, 00cd75d0
    void initialize(Runtime& rt, Object* self) const override {
        auto* data = default_provider(rt, self);
        if (!data) {
            auto* type = rt.world.linker().find_class("Engine.UIDynamicFieldProvider");
            if (!type) return;
            data = rt.vm.new_object(type, self, names().make(data_));
            rt.world.set_object(self, data_, data);
            all_lists(false).erase(data), all_lists(true).erase(data);
        }
        start_fields(data);
    }
    void fields(Runtime& rt, Object* self, std::vector<Field>& out) const override {
        if (auto* data = default_provider(rt, self)) provider(data).fields(rt, data, out);
    }
    bool get(Runtime& rt, Object* self, const std::string& field, int32_t index, FieldValue& out) const override {
        auto* data = default_provider(rt, self);
        return data && provider(data).get(rt, data, field, index, out);
    }
    bool set(Runtime& rt, Object* self, const std::string& field, int32_t index, const FieldValue& value) const override {
        auto* data = default_provider(rt, self);
        if (!data) return false;
        if (adds_) add_field(data, names().make(field), uint8_t(value.type), false, nullptr);
        return provider(data).set(rt, data, field, index, value);
    }
};

// ---- the natives ----

void answer(uint8_t* r, bool yes) {
    const uint32_t value = yes;
    if (r) std::memcpy(r, &value, sizeof value);
}
int32_t int_or(Vm& vm, Frame& f, int32_t otherwise) {
    const int32_t value = vm.get_int(f);
    return vm.last_parm_given() ? value : otherwise;
}
struct Room {
    alignas(8) uint8_t bytes[16] = {};
    ScriptArray* at(Vm& vm, Frame& f) { return reinterpret_cast<ScriptArray*>(vm.get_ref(f, bytes)); }
};

// 00cb11d0: the value of a field for a script, without the way through other providers.
// 0x00cb11d0
void GetFieldValueFromScript(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Room text;
    const auto field = str_get(*text.at(vm, f));
    alignas(8) uint8_t room[256] = {};
    auto* out = vm.get_ref(f, room);
    const int32_t index = int_or(vm, f, -1);
    vm.finish(f);
    FieldValue value;
    auto* rt = data_runtime();
    const bool done = rt && provider(self).get(*rt, self, field, index, value);
    if (done || value.set) give_value(vm, "Engine.UIDataProvider.GetFieldValueFromScript", out, names().make_split(field), value);
    answer(r, done);
}
void InitializeRuntimeFields(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    (void)r;
    start_fields(self);
}
void AddField(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name field = vm.get_name(f);
    const uint8_t type = vm.get_byte(f);
    const bool persistent = vm.get_bool(f);
    int32_t room = -1;
    auto* count = reinterpret_cast<int32_t*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&room)));
    vm.finish(f);
    answer(r, add_field(self, field, type, persistent, count));
}
void RemoveField(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name field = vm.get_name(f);
    vm.finish(f);
    answer(r, remove_field(self, field));
}
void FindFieldIndex(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name field = vm.get_name(f);
    const bool persistent = vm.get_bool(f);
    vm.finish(f);
    if (r) put_int(r, find_field(self, field, persistent));
}
// 00cc6cc0
void ClearFields(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool again = vm.get_bool(f);
    if (!vm.last_parm_given()) again = true;
    vm.finish(f);
    empty_list(apt::property(self, "RuntimeDataFields"));
    if (again) start_fields(self);
    answer(r, true);
}
// 00cd42a0
void GetCollectionValueSchema(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name field = vm.get_name(f);
    Room room;
    auto* out = room.at(vm, f);
    const bool persistent = vm.get_bool(f);
    vm.finish(f);
    auto* cells = cells_of(self, field, persistent);
    const auto tags = cells ? cells->tags() : std::vector<Name>();
    const int32_t before = out->num;
    array_resize(*out, before + int32_t(tags.size()), sizeof(Name));
    if (!tags.empty()) std::memcpy(static_cast<Name*>(out->data) + before, tags.data(), tags.size() * sizeof(Name));
    answer(r, !tags.empty());
}
// 00ccb000
void GetCollectionValueArray(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name field = vm.get_name(f);
    Room room;
    auto* out = room.at(vm, f);
    const bool persistent = vm.get_bool(f);
    const Name tag = vm.get_name(f);
    vm.finish(f);
    const auto* texts = texts_of(self, field, tag, persistent);
    if (texts) {
        auto* text = static_cast<ScriptArray*>(out->data);
        for (int32_t i = 0; i < out->num; ++i) array_free(text[i]);
        array_free(*out);
        array_resize(*out, int32_t(texts->size()), sizeof(ScriptArray));
        for (size_t i = 0; i < texts->size(); ++i) str_set(static_cast<ScriptArray*>(out->data)[i], (*texts)[i]);
    }
    answer(r, cells_of(self, field, persistent) != nullptr);  // yes for an unknown cell of a known field, with nothing given
}
// 00cd6bd0
bool clear_texts(const Object* self, Name field, bool persistent, Name tag) {
    if (field.none()) return false;
    auto* cells = cells_of(self, field, persistent);
    if (!cells) return true;  // nothing to clear is well too
    if (!tag.none()) return cells->remove(tag), true;
    auto& all = all_lists(persistent)[self];
    all.erase(std::remove_if(all.begin(), all.end(), [&](const auto& one) { return one.first == field; }), all.end());
    return true;
}
// 00cd6a50
void SetCollectionValueArray(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name field = vm.get_name(f);
    Room room;
    const auto* in = room.at(vm, f);
    bool clear = vm.get_bool(f);
    if (!vm.last_parm_given()) clear = true;
    int_or(vm, f, -1);  // where to insert: the program does not look at it
    const bool persistent = vm.get_bool(f);
    Name tag = vm.get_name(f);
    vm.finish(f);
    if (tag.none()) tag = field;
    std::vector<std::string> texts;
    for (int32_t i = 0; i < in->num; ++i) texts.push_back(str_get(static_cast<const ScriptArray*>(in->data)[i]));
    if (field.none() || (cells_of(self, field, persistent) && !clear)) return answer(r, false);
    auto& cells = made_cells(self, field, persistent);
    cells = Cells();  // the other cells go too
    cells.make(tag) = std::move(texts);
    answer(r, true);
}
// 00cd6c70
void InsertCollectionValue(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name field = vm.get_name(f);
    Room room;
    const auto text = str_get(*room.at(vm, f));
    const int32_t index = int_or(vm, f, -1);
    const bool persistent = vm.get_bool(f), twice = vm.get_bool(f);
    const Name tag = vm.get_name(f);
    vm.finish(f);
    if (field.none()) return answer(r, false);
    auto& texts = made_cells(self, field, persistent).make(tag.none() ? field : tag);
    if (twice || place_of(texts, text) < 0)
        texts.insert(index < 0 || size_t(index) > texts.size() ? texts.end() : texts.begin() + index, text);
    answer(r, true);
}
// 00cc6db0
void RemoveCollectionValue(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name field = vm.get_name(f);
    Room room;
    const auto text = str_get(*room.at(vm, f));
    const bool persistent = vm.get_bool(f);
    const Name tag = vm.get_name(f);
    vm.finish(f);
    bool any = !field.none() && !cells_of(self, field, persistent);  // yes for a field without lists
    if (auto* texts = texts_of(self, field, tag, persistent)) {
        const auto end = std::remove_if(texts->begin(), texts->end(), [&](const std::string& one) { return same_text(one, text); });
        any = end != texts->end();
        texts->erase(end, texts->end());
    }
    answer(r, any);
}
// The program fails when the cell is unknown. Ours says no.
std::string* text_at(const Object* self, Name field, int32_t index, bool persistent, Name tag) {
    auto* texts = texts_of(self, field, tag, persistent);
    return texts && index >= 0 && size_t(index) < texts->size() ? &(*texts)[size_t(index)] : nullptr;
}
// 00cc1b90
void RemoveCollectionValueByIndex(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name field = vm.get_name(f);
    const int32_t index = vm.get_int(f);
    const bool persistent = vm.get_bool(f);
    const Name tag = vm.get_name(f);
    vm.finish(f);
    const bool there = text_at(self, field, index, persistent, tag) != nullptr;
    if (there) {
        auto& texts = *texts_of(self, field, tag, persistent);
        texts.erase(texts.begin() + index);
    }
    answer(r, there);
}
// 00cc1c40
void ReplaceCollectionValue(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name field = vm.get_name(f);
    Room room[2];
    const auto now = str_get(*room[0].at(vm, f)), wanted = str_get(*room[1].at(vm, f));
    const bool persistent = vm.get_bool(f);
    const Name tag = vm.get_name(f);
    vm.finish(f);
    auto* texts = texts_of(self, field, tag, persistent);
    const int32_t i = texts ? place_of(*texts, now) : -1;
    if (i >= 0) (*texts)[size_t(i)] = wanted;
    answer(r, i >= 0);
}
// 00cc1d00
void ReplaceCollectionValueByIndex(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name field = vm.get_name(f);
    const int32_t index = vm.get_int(f);
    Room room;
    const auto wanted = str_get(*room.at(vm, f));
    const bool persistent = vm.get_bool(f);
    const Name tag = vm.get_name(f);
    vm.finish(f);
    auto* text = text_at(self, field, index, persistent, tag);
    if (text) *text = wanted;
    answer(r, text != nullptr);
}
void ClearCollectionValueArray(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name field = vm.get_name(f);
    const bool persistent = vm.get_bool(f);
    const Name tag = vm.get_name(f);
    vm.finish(f);
    answer(r, clear_texts(self, field, persistent, tag));
}
// 00cc1dc0
void GetCollectionValue(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name field = vm.get_name(f);
    const int32_t index = vm.get_int(f);
    Room room;
    auto* out = room.at(vm, f);
    const bool persistent = vm.get_bool(f);
    const Name tag = vm.get_name(f);
    vm.finish(f);
    const auto* text = text_at(self, field, index, persistent, tag);
    if (text) str_set(*out, *text);
    answer(r, text != nullptr);
}
// 00cc1e80
void FindCollectionValueIndex(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name field = vm.get_name(f);
    Room room;
    const auto text = str_get(*room.at(vm, f));
    const bool persistent = vm.get_bool(f);
    const Name tag = vm.get_name(f);
    vm.finish(f);
    const auto* texts = texts_of(self, field, tag, persistent);
    if (r) put_int(r, texts ? place_of(*texts, text) : -1);
}

}  // namespace

void give_value(Vm& vm, const char* native, uint8_t* out, Name tag, const FieldValue& value) {
    if (const auto* own = vm.linker().find(native, "Function"))
        for (const auto* p : static_cast<const Function*>(own)->own_props)
            if (p->pk == PropKind::Struct) {
                const apt::Value one{p, out};
                std::memcpy(const_cast<uint8_t*>(one.field("PropertyTag").data), &tag, sizeof tag);
                return put_value(one, value);
            }
}

void add_fields(Runtime& rt) {
    rt.vm.register_native("Engine.UIDataProvider.GetFieldValueFromScript", GetFieldValueFromScript);
    all_lists(false).clear(), all_lists(true).clear();
    provider_class("UIDynamicFieldProvider", std::make_unique<Dynamic>());
    provider_class("SceneDataStore", std::make_unique<Front>("SceneDataProvider", false));
    provider_class("UIDataStore_Registry", std::make_unique<Front>("RegistryDataProvider", true));
    static const struct { const char* name; NativeFn run; } natives[] = {
        {"InitializeRuntimeFields", InitializeRuntimeFields}, {"AddField", AddField}, {"RemoveField", RemoveField},
        {"FindFieldIndex", FindFieldIndex}, {"ClearFields", ClearFields},
        {"GetCollectionValueSchema", GetCollectionValueSchema}, {"GetCollectionValueArray", GetCollectionValueArray},
        {"SetCollectionValueArray", SetCollectionValueArray}, {"InsertCollectionValue", InsertCollectionValue},
        {"RemoveCollectionValue", RemoveCollectionValue}, {"RemoveCollectionValueByIndex", RemoveCollectionValueByIndex},
        {"ReplaceCollectionValue", ReplaceCollectionValue}, {"ReplaceCollectionValueByIndex", ReplaceCollectionValueByIndex},
        {"ClearCollectionValueArray", ClearCollectionValueArray}, {"GetCollectionValue", GetCollectionValue},
        {"FindCollectionValueIndex", FindCollectionValueIndex}};
    for (const auto& one : natives) rt.vm.register_native(std::string("Engine.UIDynamicFieldProvider.") + one.name, one.run);
}

}  // namespace amr::ui
