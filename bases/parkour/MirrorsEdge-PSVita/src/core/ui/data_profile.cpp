// The settings of the player: Engine.OnlineProfileSettings, the class of the game on top of it, and the
// providers that show them to the menus as "<OnlinePlayerData:ProfileData.MusicVolume>".
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "core/config.h"
#include "core/core_operators.h"
#include "core/ui/data.h"
#include "core/world.h"

namespace amr::ui {

namespace {

// ---- one value: Settings.SettingsData ----
// Type, then the number, or the text and the bytes behind a pointer. A pointer of the machine does not fit in
// the four bytes of the script struct, so Value2 is the number of a text in this list, plus one.
enum DataType : uint8_t { Empty, Int32, Int64, Double, String, Float, Blob };

std::vector<std::string>& texts() {
    static std::vector<std::string> list;
    return list;
}

struct Data {
    uint8_t* type = nullptr;
    int32_t* first = nullptr;
    int32_t* second = nullptr;
    explicit operator bool() const { return type != nullptr; }

    // 00b4d430
    void clear() {
        if ((*type == String || *type == Blob) && *second > 0 && size_t(*second) <= texts().size())
            texts()[size_t(*second) - 1].clear();
        *type = Empty;
        *first = *second = 0;
    }
    void set_int(int32_t value) { clear(); *type = Int32; *first = value; }                               // 00b4da80
    void set_float(float value) { clear(); *type = Float; std::memcpy(first, &value, sizeof value); }     // 00b4db20
    // 00b4d990, 00b4db70
    void set_bytes(DataType kind, const std::string& value) {
        clear();
        *type = kind;
        *first = int32_t(value.size());
        if (value.empty()) return;
        auto& list = texts();
        auto free = std::find(list.begin(), list.end(), std::string());
        if (free == list.end()) free = list.insert(free, std::string());
        *free = value;
        *second = int32_t(free - list.begin()) + 1;
    }
    int32_t whole() const { return *type == Int32 ? *first : 0; }                                         // 00b4cf20
    // 00b4cf70
    float real() const {
        float value = 0.f;
        if (*type == Float) std::memcpy(&value, first, sizeof value);
        return value;
    }
    // 00b4d390, 00b4d3c0
    std::string bytes() const {
        const bool has = (*type == String || *type == Blob) && *second > 0 && size_t(*second) <= texts().size();
        return has ? texts()[size_t(*second) - 1] : std::string();
    }
    // 00b4f2f0
    std::string text() const {
        char out[64] = "";
        double wide;
        int64_t large;
        switch (*type) {
        case Int32: std::snprintf(out, sizeof out, "%d", *first); return out;
        case Float: std::snprintf(out, sizeof out, "%f", double(real())); return out;
        case Double:
            std::memcpy(&wide, first, 4);
            std::memcpy(reinterpret_cast<char*>(&wide) + 4, second, 4);
            std::snprintf(out, sizeof out, "%f", wide);
            return out;
        case Int64:
            std::memcpy(&large, first, 4);
            std::memcpy(reinterpret_cast<char*>(&large) + 4, second, 4);
            std::snprintf(out, sizeof out, "%lld", static_cast<long long>(large));
            return out;
        case String: return bytes();
        default: return {};
        }
    }
    // 00b4dd30
    bool set_text(const std::string& value) {
        switch (*type) {
        case Int32: set_int(int32_t(std::strtol(value.c_str(), nullptr, 10))); return true;
        case Float: set_float(float(std::atof(value.c_str()))); return true;
        case Double: {
            const double wide = std::atof(value.c_str());
            std::memcpy(first, &wide, 4);
            std::memcpy(second, reinterpret_cast<const char*>(&wide) + 4, 4);
            return true;
        }
        case String: set_bytes(String, value); return true;
        default: return false;
        }
    }
    // 00b4eaa0
    void copy(const Data& from) {
        const auto value = from.bytes();
        const auto kind = DataType(*from.type);
        const int32_t a = *from.first, b = *from.second;
        if (kind == String || kind == Blob) return set_bytes(kind, value);
        clear();
        *type = kind;
        *first = a;
        *second = b;
    }
};

Data data_of(const apt::Value& entry) {
    const auto value = entry.field("ProfileSetting").field("Data");
    auto at = [&](const char* name) { return const_cast<uint8_t*>(value.field(name).data); };
    if (!value.data) return {};
    return {at("Type"), reinterpret_cast<int32_t*>(at("Value1")), reinterpret_cast<int32_t*>(at("Value2"))};
}
int32_t id_of(const apt::Value& entry) {
    const auto held = entry.field("ProfileSetting");  // OnlineProfileSetting, else a mapping
    return (held.data ? held.field("PropertyId") : entry.field("Id")).as<int32_t>(PropKind::Int);
}

// ---- the settings ----

enum Mapping : uint8_t { Raw, Predefined, Ranged, IdMapped };
constexpr int32_t kVersion = 0x1a;   // PSI_ProfileVersionNum
constexpr int32_t kSubtitles = 1000;

class Settings {
public:
    explicit Settings(Object* self) : self_(self) {}

    apt::Value mapping(int32_t id) const {
        const auto list = apt::property(self_, "ProfileMappings");
        for (int32_t i = 0; i < list.array().num; ++i)
            if (id_of(list.element(i)) == id) return list.element(i);
        return {};
    }
    Data data(int32_t id) const {
        const auto list = apt::property(self_, "ProfileSettings");
        for (int32_t i = 0; i < list.array().num; ++i)
            if (id_of(list.element(i)) == id) return data_of(list.element(i));
        return {};
    }
    static uint8_t type(const apt::Value& mapping) { return mapping.data ? *mapping.field("MappingType").data : 0xff; }

    // 01018190
    bool id(Name name, int32_t& out) const {
        const auto list = apt::property(self_, "ProfileMappings");
        for (int32_t i = 0; i < list.array().num; ++i)
            if (name_key(list.element(i).field("Name").as<Name>(PropKind::Name)) == name_key(name)) {
                out = id_of(list.element(i));
                return true;
            }
        return false;
    }
    Name name(int32_t id) const { return mapping(id).field("Name").as<Name>(PropKind::Name); }              // 010181e0
    // 01018c20
    std::string header(int32_t id) const {
        return str_get(mapping(id).field("ColumnHeaderText").as<ScriptArray>(PropKind::Str));
    }
    // 01018cb0
    bool value(int32_t id, std::string& out) const {
        const auto map = mapping(id);
        const auto held = data(id);
        if (!map.data || !held) return false;
        if (type(map) != IdMapped) {
            out = held.text();
            return true;
        }
        const auto list = map.field("ValueMappings");
        for (int32_t i = 0; i < list.array().num; ++i)
            if (id_of(list.element(i)) == held.whole()) {
                out = names().str(list.element(i).field("Name").as<Name>(PropKind::Name));
                return true;
            }
        return false;
    }
    // 01018270
    Name value_name(int32_t id) const {
        const auto map = mapping(id);
        const auto held = data(id);
        if (!map.data || !held || type(map) != IdMapped) return {};
        const auto list = map.field("ValueMappings");
        for (int32_t i = 0; i < list.array().num; ++i)
            if (id_of(list.element(i)) == held.whole()) return list.element(i).field("Name").as<Name>(PropKind::Name);
        return {};
    }
    // 01018e10
    bool values(int32_t id, std::vector<Name>& out) const {
        const auto map = mapping(id);
        if (type(map) != IdMapped) return false;
        const auto list = map.field("ValueMappings");
        for (int32_t i = 0; i < list.array().num; ++i)
            out.push_back(list.element(i).field("Name").as<Name>(PropKind::Name));
        return true;
    }
    // 01018690
    bool set_value(int32_t id, const std::string& text) const {
        const auto map = mapping(id);
        auto held = data(id);
        if (!map.data || !held) return false;
        if (type(map) != IdMapped) {
            held.set_text(text);
            return true;
        }
        const auto list = map.field("ValueMappings");
        for (int32_t i = 0; i < list.array().num; ++i)
            if (same_text(names().str(list.element(i).field("Name").as<Name>(PropKind::Name)), text)) {
                held.set_int(id_of(list.element(i)));
                return true;
            }
        return false;
    }
    // 01018950
    bool range(int32_t id, float& low, float& high, float& step, bool& whole) const {
        const auto map = mapping(id);
        const auto held = data(id);
        if (type(map) != Ranged || !held) return false;
        low = map.field("MinVal").as<float>(PropKind::Float);
        high = map.field("MaxVal").as<float>(PropKind::Float);
        step = map.field("RangeIncrement").as<float>(PropKind::Float);
        whole = *held.type == Int32;
        return true;
    }
    // 010189f0
    bool set_ranged(int32_t id, float value) const {
        float low, high, step;
        bool whole;
        if (!range(id, low, high, step, whole)) return false;
        value = value < low ? low : high < value ? high : value;
        if (whole) value = float(int32_t(value));
        auto held = data(id);
        if (*held.type == Int32) held.set_int(int32_t(value));
        else if (*held.type == Float) held.set_float(value);
        else return false;
        return true;
    }
    // 01018ae0
    bool ranged(int32_t id, float& out) const {
        const auto held = data(id);
        if (!held) return false;
        if (*held.type == Int32) out = float(held.whole());
        else if (*held.type == Float) out = held.real();
        else return false;
        return true;
    }

    Data append(uint8_t owner, int32_t id) const {
        const Property* p = nullptr;
        auto* list = reinterpret_cast<ScriptArray*>(slot(self_, "ProfileSettings", &p));
        array_resize(*list, list->num + 1, prop_element_stride(prop_inner(p)));
        const auto entry = apt::property(self_, "ProfileSettings").element(list->num - 1);
        *const_cast<uint8_t*>(entry.field("Owner").data) = owner;
        std::memcpy(const_cast<uint8_t*>(entry.field("ProfileSetting").field("PropertyId").data), &id, sizeof id);
        return data_of(entry);
    }
    // 01019080
    void append_version() const {
        if (!data(kVersion)) append(2, kVersion).set_int(get_int(self_, "VersionNumber"));
    }
    // 01018f00
    void defaults(World& world) const {
        const Property* p = nullptr;
        auto* list = reinterpret_cast<ScriptArray*>(slot(self_, "ProfileSettings", &p));
        const auto old = apt::property(self_, "ProfileSettings");
        for (int32_t i = 0; i < list->num; ++i)
            if (auto held = data_of(old.element(i))) held.clear();
        array_free(*list);
        *list = {};
        const auto from = apt::property(self_, "DefaultSettings");
        for (int32_t i = 0; i < from.array().num; ++i) {
            const auto entry = from.element(i);
            append(*entry.field("Owner").data, id_of(entry)).copy(data_of(entry));
        }
        append_version();
        world.event(self_, "ScriptSetToDefaults");
    }

private:
    Object* self_;
};

// ---- the script natives ----

// The natives of a class take their arguments in the order of the script, then an "out" by its address.
#define OUT(type, name)            \
    alignas(8) uint8_t name##_[16] = {}; \
    auto* name = reinterpret_cast<type*>(vm.get_ref(f, name##_))
#define ANSWER(value)                 \
    do {                              \
        const bool good = (value);    \
        if (r) put_bool(r, good);     \
    } while (0)

void GetId(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name name = vm.get_name(f);
    OUT(int32_t, id);
    vm.finish(f);
    ANSWER(Settings(self).id(name, *id));
}
void GetName(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t id = vm.get_int(f);
    vm.finish(f);
    if (r) put_name(r, Settings(self).name(id));
}
void GetHeader(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t id = vm.get_int(f);
    vm.finish(f);
    if (r) put_str(r, Settings(self).header(id));
}
// 01018230
void IsIdMapped(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t id = vm.get_int(f);
    vm.finish(f);
    ANSWER(Settings::type(Settings(self).mapping(id)) == IdMapped);
}
// 0x00aff1f0
void GetValue(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t id = vm.get_int(f);
    OUT(ScriptArray, value);
    vm.finish(f);
    std::string text;
    const bool found = Settings(self).value(id, text);
    if (found) str_set(*value, text);
    ANSWER(found);
}
void GetValueName(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t id = vm.get_int(f);
    vm.finish(f);
    if (r) put_name(r, Settings(self).value_name(id));
}
void GetValues(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t id = vm.get_int(f);
    OUT(ScriptArray, list);
    vm.finish(f);
    std::vector<Name> names;
    const bool found = Settings(self).values(id, names);
    for (const Name name : names) {
        array_resize(*list, list->num + 1, sizeof name);
        std::memcpy(static_cast<uint8_t*>(list->data) + size_t(list->num - 1) * sizeof name, &name, sizeof name);
    }
    ANSWER(found);
}
// 01017f20
void GetValueByName(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name name = vm.get_name(f);
    OUT(ScriptArray, value);
    vm.finish(f);
    int32_t id;
    std::string text;
    const bool found = Settings(self).id(name, id) && Settings(self).value(id, text);
    if (found) str_set(*value, text);
    ANSWER(found);
}
// 01017f70
void SetValueByName(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name name = vm.get_name(f);
    OUT(ScriptArray, value);
    vm.finish(f);
    int32_t id;
    ANSWER(Settings(self).id(name, id) && Settings(self).set_value(id, str_get(*value)));
}
// 0x00c99b90
void SetValue(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t id = vm.get_int(f);
    OUT(ScriptArray, value);
    vm.finish(f);
    ANSWER(Settings(self).set_value(id, str_get(*value)));
}

// The six below look at the kind of the setting: an id for a named value, a number for a raw one.
Data held(Object* self, int32_t id, Mapping want) {
    const Settings all(self);
    return Settings::type(all.mapping(id)) == want ? all.data(id) : Data{};
}
// 01018350
void GetValueId(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t id = vm.get_int(f);
    OUT(int32_t, value);
    vm.finish(f);
    const auto data = held(self, id, IdMapped);
    if (data) *value = data.whole();
    ANSWER(bool(data));
}
// 010183c0
void GetValueInt(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t id = vm.get_int(f);
    OUT(int32_t, value);
    vm.finish(f);
    const auto data = held(self, id, Raw);
    if (data) *value = data.whole();
    ANSWER(bool(data));
}
// 01018430
void GetValueFloat(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t id = vm.get_int(f);
    OUT(float, value);
    vm.finish(f);
    const auto data = held(self, id, Raw);
    if (data) *value = data.real();
    ANSWER(bool(data));
}
// 010184a0
void SetValueId(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t id = vm.get_int(f), value = vm.get_int(f);
    vm.finish(f);
    auto data = held(self, id, IdMapped);
    if (data) data.set_int(value);
    ANSWER(bool(data));
}
// 010187a0
void SetValueInt(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t id = vm.get_int(f), value = vm.get_int(f);
    vm.finish(f);
    auto data = held(self, id, Raw);
    if (data) data.set_int(value);
    ANSWER(bool(data));
}
// 01018810
void SetValueFloat(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t id = vm.get_int(f);
    const float value = vm.get_float(f);
    vm.finish(f);
    auto data = held(self, id, Raw);
    if (data) data.set_float(value);
    ANSWER(bool(data));
}

void SetToDefaults(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    Settings(self).defaults(*vm.world);
}
// 011b9780: the game shows subtitles from the start to who plays in French.
// 0x011b9780
void GameSetToDefaults(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    profile_defaults(*vm.world, self);
}
// 01018880
void AppendVersionToReadIds(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    const auto ids = apt::property(self, "ProfileSettingIds");
    for (int32_t i = 0; i < ids.array().num; ++i)
        if (ids.element(i).as<int32_t>(PropKind::Int) == kVersion) return;
    auto* list = reinterpret_cast<ScriptArray*>(slot(self, "ProfileSettingIds"));
    array_resize(*list, list->num + 1, sizeof kVersion);
    std::memcpy(static_cast<uint8_t*>(list->data) + size_t(list->num - 1) * sizeof kVersion, &kVersion, sizeof kVersion);
}
void AppendVersionToSettings(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    Settings(self).append_version();
}
// 01018510
void GetVersion(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    const auto data = Settings(self).data(kVersion);
    if (r) put_int(r, data ? data.whole() : -1);
}
// 01018550
void SetDefaultVersion(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    if (auto data = Settings(self).data(kVersion)) data.set_int(get_int(self, "VersionNumber"));
}
// 01018910
void GetMappingType(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t id = vm.get_int(f);
    OUT(uint8_t, type);
    vm.finish(f);
    const auto map = Settings(self).mapping(id);
    if (map.data) *type = Settings::type(map);
    ANSWER(map.data != nullptr);
}
void GetRange(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t id = vm.get_int(f);
    OUT(float, low);
    OUT(float, high);
    OUT(float, step);
    OUT(uint8_t, whole);
    vm.finish(f);
    bool as_int = false;
    const bool found = Settings(self).range(id, *low, *high, *step, as_int);
    if (found) *whole = as_int;
    ANSWER(found);
}
void SetRanged(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t id = vm.get_int(f);
    const float value = vm.get_float(f);
    vm.finish(f);
    ANSWER(Settings(self).set_ranged(id, value));
}
void GetRanged(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t id = vm.get_int(f);
    OUT(float, value);
    vm.finish(f);
    ANSWER(Settings(self).ranged(id, *value));
}

// ---- the providers ----

// One setting with named values: "ProfileData.GameDifficulty" and the list of its names.
class ProfileList : public Provider {
    static Settings settings(Runtime& rt, Object* self) { return Settings(rt.world.get_object(self, "ProfileSettings")); }
    static Name tag(const Object* self) { return apt::property(self, "ProfileSettingsName").as<Name>(PropKind::Name); }
    // 00cc4240
    static bool mine(const Object* self, const std::string& field) {
        std::string rest = field, first;  // "GameDifficulty", or "ProfileData.GameDifficulty"
        return same_text(names().str(tag(self)), cut_provider(rest, first) ? rest : first);
    }
    static int32_t find(const Object* self, Name name) {
        const auto list = apt::property(self, "Values");
        for (int32_t i = 0; i < list.array().num; ++i)
            if (name_key(list.element(i).as<Name>(PropKind::Name)) == name_key(name)) return i;
        return -1;
    }

    // 00cb6950
    void fields(Runtime&, Object* self, std::vector<Field>& out) const override {
        out.push_back({names().str(tag(self)), FieldType::Collection, {}});
    }
    // 00cc4360
    bool get(Runtime& rt, Object* self, const std::string& field, int32_t, FieldValue& out) const override {
        if (!mine(self, field)) return false;
        const Name value = settings(rt, self).value_name(get_int(self, "ProfileSettingId"));
        if (value.index == 0) return false;
        out.type = FieldType::Collection;
        out.text = names().str(value);
        out.set = true;
        if (const int32_t row = find(self, value); row >= 0 &&
            std::find(out.rows.begin(), out.rows.end(), row) == out.rows.end()) out.rows.push_back(row);
        return true;
    }
    // 00cc4460
    bool set(Runtime& rt, Object* self, const std::string& field, int32_t, const FieldValue& value) const override {
        if (!mine(self, field)) return false;
        std::string text = value.text;
        const auto list = apt::property(self, "Values");
        if (!value.rows.empty() && (value.type == FieldType::Collection || text.empty())) {
            const auto row = list.element(value.rows[0]);
            if (row.data) text = names().str(row.as<Name>(PropKind::Name));
        }
        int32_t id;
        const auto all = settings(rt, self);
        return all.id(tag(self), id) && all.set_value(id, text);
    }
    // 00cc4590
    Object* resolve_list(Runtime&, Object* self, const std::string& field) const override {
        return mine(self, field) ? self : nullptr;
    }
    void tags(Runtime&, Object* self, const std::string& field, std::vector<Name>& out) const override {
        if (mine(self, field)) out.push_back(tag(self));
    }
    // 00cc4900
    bool rows(Runtime&, Object* self, const std::string& field, std::vector<int32_t>& out) const override {
        if (!mine(self, field)) return false;
        const int32_t count = apt::property(self, "Values").array().num;
        for (int32_t i = 0; i < count; ++i) out.push_back(i);
        return true;
    }
    // 00cc46b0
    bool cell(Runtime&, Object* self, const std::string& field, int32_t row, Name, FieldValue& out) const override {
        const auto value = apt::property(self, "Values").element(row);
        if (!mine(self, field) || !value.data) return false;
        out.type = FieldType::Property;
        out.text = names().str(value.as<Name>(PropKind::Name));
        out.set = true;
        return true;
    }

public:
    // 00cb6840 for a setting with ids, 00cbc750 for one with a list of values.
    static bool bind(Runtime& rt, Object* self, Object* profile, int32_t id) {
        const Settings all(profile);
        const auto map = all.mapping(id);
        rt.world.set_object(self, "ProfileSettings", profile);
        set_int(self, "ProfileSettingId", id);
        const Name name = all.name(id);
        std::memcpy(slot(self, "ProfileSettingsName"), &name, sizeof name);
        set_text(self, "ColumnHeaderText", all.header(id));
        std::vector<Name> values;
        if (!all.values(id, values)) {
            const auto list = map.field("PredefinedValues");
            for (int32_t i = 0; i < list.array().num; ++i) {
                const auto entry = list.element(i);
                auto at = [&](const char* part) {
                    return reinterpret_cast<int32_t*>(const_cast<uint8_t*>(entry.field(part).data));
                };
                const Data value{reinterpret_cast<uint8_t*>(at("Type")), at("Value1"), at("Value2")};
                if (value) values.push_back(names().make_split(value.text()));
            }
        }
        auto* out = reinterpret_cast<ScriptArray*>(slot(self, "Values"));
        array_resize(*out, int32_t(values.size()), sizeof(Name));
        if (!values.empty()) std::memcpy(out->data, values.data(), values.size() * sizeof(Name));
        return name.index != 0;
    }
};

// "ProfileData": every setting by its name.
class Profile : public Provider {
    static Object* list_of(const Object* self, int32_t id) {
        const auto list = apt::property(self, "ProfileSettingsArrayProviders");
        for (int32_t i = 0; i < list.array().num; ++i)
            if (list.element(i).field("ProfileSettingsId").as<int32_t>(PropKind::Int) == id)
                return list.element(i).field("Provider").object();
        return nullptr;
    }

    // 00cbc6a0
    Object* resolve_list(Runtime&, Object* self, const std::string& field) const override {
        const auto list = apt::property(self, "ProfileSettingsArrayProviders");
        for (int32_t i = 0; i < list.array().num; ++i)
            if (same_text(names().str(list.element(i).field("ProfileSettingsName").as<Name>(PropKind::Name)), field))
                return list.element(i).field("Provider").object();
        return nullptr;
    }
    // 00cb6610
    void fields(Runtime& rt, Object* self, std::vector<Field>& out) const override {
        const auto maps = apt::property(rt.world.get_object(self, "Profile"), "ProfileMappings");
        for (int32_t i = 0; i < maps.array().num; ++i) {
            const auto map = maps.element(i);
            const auto type = Settings::type(map);
            out.push_back({names().str(map.field("Name").as<Name>(PropKind::Name)),
                           type == Ranged ? FieldType::RangeProperty
                           : list_of(self, id_of(map)) ? FieldType::Collection : FieldType::Property, {}});
        }
    }
    // 00cb63f0
    bool get(Runtime& rt, Object* self, const std::string& field, int32_t index, FieldValue& out) const override {
        const Settings all(rt.world.get_object(self, "Profile"));
        int32_t id;
        if (!all.id(names().make_split(field), id)) return false;
        if (Settings::type(all.mapping(id)) == Ranged) {
            out.type = FieldType::RangeProperty;
            all.range(id, out.minimum, out.maximum, out.nudge, out.whole_numbers);
            all.ranged(id, out.current);
            out.set = true;
            return true;
        }
        if (!all.value(id, out.text)) return false;
        out.type = FieldType::Property;
        out.set = true;
        if (auto* list = list_of(self, id)) provider(list).get(rt, list, field, index, out);
        return true;
    }
    // 00cc3d10
    bool set(Runtime& rt, Object* self, const std::string& field, int32_t index, const FieldValue& value) const override {
        const Settings all(rt.world.get_object(self, "Profile"));
        int32_t id;
        if (!all.id(names().make_split(field), id)) return false;
        const auto type = Settings::type(all.mapping(id));
        bool done = false, changed = false;
        if (type == Ranged) {
            float before = 0.f;
            all.ranged(id, before);
            done = all.set_ranged(id, value.current);
            changed = done && before != value.current;
        } else {
            std::string before;
            all.value(id, before);
            auto* list = type == IdMapped ? list_of(self, id) : nullptr;
            done = list ? provider(list).set(rt, list, field, index, value) : all.set_value(id, value.text);
            std::string after;
            all.value(id, after);
            changed = done && !same_text(before, after);
        }
        if (changed) {
            const Name name = names().make_split(names().str(apt::property(self, "ProviderName").as<Name>(PropKind::Name)) + "." + field);
            rt.world.event_parms(self, "NotifyPropertyChanged", [&](Function* fn, uint8_t* parms) {
                if (!fn->own_props.empty()) std::memcpy(parms + fn->own_props[0]->offset, &name, sizeof name);
            }, nullptr);
        }
        return done;
    }

public:
    // 00ccb7f0
    static void bind(Runtime& rt, Object* self, Object* profile) {
        rt.world.set_object(self, "Profile", profile);
        const Property* p = nullptr;
        auto* list = reinterpret_cast<ScriptArray*>(slot(self, "ProfileSettingsArrayProviders", &p));
        const auto maps = apt::property(profile, "ProfileMappings");
        for (int32_t i = 0; i < maps.array().num; ++i) {
            const auto map = maps.element(i);
            const auto type = Settings::type(map);
            if (type != IdMapped && type != Predefined) continue;
            auto* one = make(rt, "Engine.UIDataProvider_OnlineProfileSettingsArray", self);
            if (!ProfileList::bind(rt, one, profile, id_of(map))) continue;
            array_resize(*list, list->num + 1, prop_element_stride(prop_inner(p)));
            const auto entry = apt::property(self, "ProfileSettingsArrayProviders").element(list->num - 1);
            const int32_t id = id_of(map);
            const Name name = map.field("Name").as<Name>(PropKind::Name);
            std::memcpy(const_cast<uint8_t*>(entry.field("ProfileSettingsId").data), &id, sizeof id);
            std::memcpy(const_cast<uint8_t*>(entry.field("ProfileSettingsName").data), &name, sizeof name);
            std::memcpy(const_cast<uint8_t*>(entry.field("Provider").data), &one, sizeof one);
        }
    }
};

// The store. Friends, players, clans and messages are online: they do not exist here.
class PlayerData : public Provider {
    // 00ccfa40
    void fields(Runtime& rt, Object* self, std::vector<Field>& out) const override {
        out.push_back({"PlayerNickName", FieldType::Property, {}});
        out.push_back({"NumNewDownloadsAvailable", FieldType::Property, {}});
        out.push_back({"TotalDownloadsAvailable", FieldType::Property, {}});
        if (auto* profile = rt.world.get_object(self, "ProfileProvider"))
            out.push_back({names().str(apt::property(profile, "ProviderName").as<Name>(PropKind::Name)),
                           FieldType::Provider, {profile}});
    }
    // 00cbc400
    bool get(Runtime&, Object* self, const std::string& field, int32_t, FieldValue& out) const override {
        if (same_text(field, "PlayerNickName")) out.text = get_text(self, "PlayerNick");
        else if (same_text(field, "NumNewDownloadsAvailable")) out.text = std::to_string(get_int(self, "NumNewDownloads"));
        else if (same_text(field, "TotalDownloadsAvailable")) out.text = std::to_string(get_int(self, "NumTotalDownloads"));
        else return false;
        out.type = FieldType::Property;
        out.set = true;
        return true;
    }
    // 00cc3b30
    Object* resolve_list(Runtime& rt, Object* self, const std::string& field) const override {
        std::string rest = field, first;
        auto* profile = rt.world.get_object(self, "ProfileProvider");
        if (!cut_provider(rest, first) || !profile ||
            !same_text(first, names().str(apt::property(profile, "ProviderName").as<Name>(PropKind::Name)))) return nullptr;
        return provider(profile).resolve_list(rt, profile, rest);
    }
    // 00cd2b00, 00cce470
    void initialize(Runtime& rt, Object* self) const override {
        if (!apt::property(self, "ProfileSettingsClass").object())
            if (Object* type = rt.world.linker().find_class(get_text(self, "ProfileSettingsClassName")))
                std::memcpy(slot(self, "ProfileSettingsClass"), &type, sizeof type);
        if (!rt.world.get_object(self, "ProfileProvider"))
            rt.world.set_object(self, "ProfileProvider", make(rt, "Engine.UIDataProvider_OnlineProfileSettings", self));
    }
    // 00cb3960
    void registered(Runtime& rt, Object* self, Object* player) const override {
        // The four providers before this one are the online ones: friends, messages, players, clan.
        auto* provider = rt.world.get_object(self, "ProfileProvider");
        auto* type = static_cast<Class*>(apt::property(self, "ProfileSettingsClass").object());
        auto on_register = [&](Object* to) {
            rt.world.event_parms(to, "OnRegister", [&](Function* fn, uint8_t* parms) {
                if (!fn->own_props.empty()) std::memcpy(parms + fn->own_props[0]->offset, &player, sizeof player);
            }, nullptr);
        };
        if (provider && type) {
            auto* profile = rt.vm.new_object(type, provider, type->name);
            profile_defaults(rt.world, profile);  // the constructor of the PC does it
            settings_of_console(profile);
            Profile::bind(rt, provider, profile);
            on_register(provider);  // 00cb0580: its script reads the file of the player
        }
        on_register(self);
    }
};

#undef ANSWER
#undef OUT

}  // namespace

// A run of a time trial: the times between, the whole time, the mean speed and the distance, in one block.
// Its setting must be a raw one.
static bool raw_setting(Object* self, int32_t id) {
    const auto map = Settings(self).mapping(id);
    return map.data && Settings::type(map) == Raw && Settings(self).data(id);
}
// 0x011b8bd0, 011b9930
static void SetStretch(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t id = vm.get_int(f);
    const float total = vm.get_float(f);
    alignas(8) uint8_t room[16] = {};
    const auto* times = reinterpret_cast<const ScriptArray*>(vm.get_ref(f, room));
    std::string block;
    if (times->data && times->num > 0) block.assign(static_cast<const char*>(times->data), size_t(times->num) * sizeof(float));
    const float rest[3] = {total, vm.get_float(f), vm.get_float(f)};
    vm.finish(f);
    const uint32_t done = raw_setting(self, id);
    block.append(reinterpret_cast<const char*>(rest), sizeof rest);
    if (done) Settings(self).data(id).set_bytes(Blob, block);
    if (r) std::memcpy(r, &done, sizeof done);
}
// 0x011b8d90, 011b9b10
static void GetStretch(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t id = vm.get_int(f);
    alignas(8) uint8_t room[4][16] = {};
    auto* total = vm.get_ref(f, room[0]);
    auto* times = reinterpret_cast<ScriptArray*>(vm.get_ref(f, room[1]));
    auto* speed = vm.get_ref(f, room[2]);
    auto* distance = vm.get_ref(f, room[3]);
    vm.finish(f);
    const std::string block = raw_setting(self, id) ? Settings(self).data(id).bytes() : std::string();
    const uint32_t done = block.size() >= 3 * sizeof(float);
    if (done) {
        const size_t between = block.size() - 3 * sizeof(float);
        const int32_t had = times->num;
        array_resize(*times, had + int32_t(between / sizeof(float)), sizeof(float));
        if (between) std::memcpy(static_cast<uint8_t*>(times->data) + size_t(had) * sizeof(float), block.data(), between);
        std::memcpy(total, block.data() + between, sizeof(float));
        std::memcpy(speed, block.data() + between + 4, sizeof(float));
        std::memcpy(distance, block.data() + between + 8, sizeof(float));
    }
    if (r) std::memcpy(r, &done, sizeof done);
}
// 0x011aa080, 011b37b0
static void GetStretchTotal(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t id = vm.get_int(f);
    alignas(8) uint8_t room[16] = {};
    auto* total = vm.get_ref(f, room);
    vm.finish(f);
    const std::string block = raw_setting(self, id) ? Settings(self).data(id).bytes() : std::string();
    const uint32_t done = block.size() >= 3 * sizeof(float);
    if (done) std::memcpy(total, block.data() + block.size() - 12, sizeof(float));
    if (r) std::memcpy(r, &done, sizeof done);
}

// 011c2600 fills the settings 501 to 549 with the keys of the keyboard out of TdInput.ini. There is no keyboard
// here, and the pages that show them are not reachable: they stay as the scripts made them.
static void NoKeys(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.get_object(f);
    vm.finish(f);
}

// 011c4db0: the language that the game runs in. "Restore defaults" asks for it: the subtitles stay on in French.
static void GetLanguage(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    const auto* config = vm.world->game_config();
    if (r) put_name(r, names().make(config ? config->language : "INT"));
}

void profile_defaults(World& world, Object* profile) {
    const Settings all(profile);
    all.defaults(world);
    const auto* config = world.game_config();
    if (auto data = all.data(kSubtitles); data && config && same_text(config->language, "FRA")) data.set_int(1);
}

bool setting_number(const Object* profile, int32_t id, float& out) {
    return Settings(const_cast<Object*>(profile)).ranged(id, out);
}
bool setting_whole(const Object* profile, int32_t id, int32_t& out) {
    const auto held = Settings(const_cast<Object*>(profile)).data(id);
    if (!held || *held.type != Int32) return false;
    out = held.whole();
    return true;
}
bool setting_choice(const Object* profile, int32_t id, int32_t& out) {
    const auto data = held(const_cast<Object*>(profile), id, IdMapped);
    if (data) out = data.whole();
    return bool(data);
}
bool setting_default(const Object* profile, int32_t id, float& out) {
    const auto list = apt::property(profile, "DefaultSettings");
    for (int32_t i = 0; i < list.array().num; ++i) {
        if (id_of(list.element(i)) != id) continue;
        const auto held = data_of(list.element(i));
        out = *held.type == Float ? held.real() : float(held.whole());
        return true;
    }
    return false;
}
bool setting_limits(const Object* profile, int32_t id, float& low, float& high) {
    float step;
    bool whole;
    return Settings(const_cast<Object*>(profile)).range(id, low, high, step, whole);
}
bool set_setting_number(Object* profile, int32_t id, float value) {
    auto held = Settings(profile).data(id);
    if (!held) return false;
    if (*held.type == Float) held.set_float(value);
    else held.set_int(int32_t(value));
    return true;
}
bool setting_text(const Object* profile, int32_t id, std::string& out) {
    const auto held = Settings(const_cast<Object*>(profile)).data(id);
    if (!held || *held.type != String) return false;
    out = held.text();
    return true;
}
bool set_setting_text(Object* profile, int32_t id, const std::string& value) {
    auto held = Settings(profile).data(id);
    if (!held) return false;
    held.set_bytes(String, value);
    return true;
}
void settings_of_console(Object* profile) {
    const auto list = apt::property(profile, "DefaultSettings");
    for (const int32_t id : {250, 402}) {  // ControllerVibration, ControllerTilt
        for (int32_t i = 0; i < list.array().num; ++i)
            if (id_of(list.element(i)) == id) data_of(list.element(i)).set_int(0);
        set_setting_number(profile, id, 0.f);
    }
}
void append_settings_version(Object* profile) { Settings(profile).append_version(); }

void copy_settings(const Object* from, Object* to) {
    const auto source = apt::property(from, "ProfileSettings");
    const Settings all(to);
    for (int32_t i = 0; i < source.array().num; ++i) {
        const auto entry = source.element(i);
        const int32_t id = id_of(entry);
        const auto list = apt::property(to, "ProfileSettings");
        if (i >= list.array().num) {
            all.append(*entry.field("Owner").data, id).copy(data_of(entry));
            continue;
        }
        const auto target = list.element(i);
        *const_cast<uint8_t*>(target.field("Owner").data) = *entry.field("Owner").data;
        std::memcpy(const_cast<uint8_t*>(target.field("ProfileSetting").field("PropertyId").data), &id, sizeof id);
        data_of(target).copy(data_of(entry));
    }
}

// Each setting: number, type, then two words, or the size and the bytes of a text or a block.
std::vector<uint8_t> take_settings(const Object* profile) {
    std::vector<uint8_t> out;
    auto word = [&](int32_t value) {
        for (int shift = 0; shift < 32; shift += 8) out.push_back(uint8_t(uint32_t(value) >> shift));
    };
    const auto list = apt::property(profile, "ProfileSettings");
    word(list.array().num);
    for (int32_t i = 0; i < list.array().num; ++i) {
        const auto held = data_of(list.element(i));
        word(id_of(list.element(i)));
        word(*held.type);
        if (*held.type == String || *held.type == Blob) {
            const auto bytes = held.bytes();
            word(int32_t(bytes.size()));
            out.insert(out.end(), bytes.begin(), bytes.end());
        } else {
            word(*held.first);
            word(*held.second);
        }
    }
    return out;
}
bool put_settings(Object* profile, const std::vector<uint8_t>& content) {
    size_t at = 0;
    bool good = true;
    auto word = [&]() -> int32_t {
        if (content.size() - at < 4) return good = false, 0;
        uint32_t value = 0;
        for (int shift = 0; shift < 32; shift += 8) value |= uint32_t(content[at++]) << shift;
        return int32_t(value);
    };
    const Settings all(profile);
    for (int32_t left = word(); good && left > 0; --left) {
        const int32_t id = word(), type = word(), first = word();
        const bool bytes = type == String || type == Blob;
        const int32_t second = bytes ? 0 : word();
        if (!good || type < Empty || type > Blob) return false;
        auto held = all.data(id);
        if (held && *held.type != type && *held.type != Empty) held = {};  // another meaning than ours
        if (!bytes) {
            if (!held) continue;
            held.clear();
            *held.type = uint8_t(type);
            *held.first = first;
            *held.second = second;
            continue;
        }
        if (first < 0 || size_t(first) > content.size() - at) return false;
        if (held) held.set_bytes(DataType(type), std::string(content.begin() + ptrdiff_t(at), content.begin() + ptrdiff_t(at) + first));
        at += size_t(first);
    }
    return good && at == content.size();
}

void add_profile(Runtime& rt) {
    provider_class("UIDataStore_OnlinePlayerData", std::make_unique<PlayerData>());
    provider_class("UIDataProvider_OnlineProfileSettings", std::make_unique<Profile>());
    provider_class("UIDataProvider_OnlineProfileSettingsArray", std::make_unique<ProfileList>());
    static const struct { const char* name; NativeFn run; } natives[] = {
        {"GetProfileSettingId", GetId}, {"GetProfileSettingName", GetName},
        {"GetProfileSettingColumnHeader", GetHeader}, {"IsProfileSettingIdMapped", IsIdMapped},
        {"GetProfileSettingValue", GetValue}, {"GetProfileSettingValueName", GetValueName},
        {"GetProfileSettingValues", GetValues}, {"GetProfileSettingValueByName", GetValueByName},
        {"SetProfileSettingValueByName", SetValueByName}, {"SetProfileSettingValue", SetValue},
        {"GetProfileSettingValueId", GetValueId}, {"GetProfileSettingValueInt", GetValueInt},
        {"GetProfileSettingValueFloat", GetValueFloat}, {"SetProfileSettingValueId", SetValueId},
        {"SetProfileSettingValueInt", SetValueInt}, {"SetProfileSettingValueFloat", SetValueFloat},
        {"SetToDefaults", SetToDefaults}, {"AppendVersionToReadIds", AppendVersionToReadIds},
        {"AppendVersionToSettings", AppendVersionToSettings}, {"GetVersionNumber", GetVersion},
        {"SetDefaultVersionNumber", SetDefaultVersion}, {"GetProfileSettingMappingType", GetMappingType},
        {"GetProfileSettingRange", GetRange}, {"SetRangedProfileSettingValue", SetRanged},
        {"GetRangedProfileSettingValue", GetRanged}};
    for (const auto& native : natives)
        rt.vm.register_native(std::string("Engine.OnlineProfileSettings.") + native.name, native.run);
    rt.vm.register_native("TdGame.TdProfileSettings.SetTTStretchTime", SetStretch);
    rt.vm.register_native("TdGame.TdProfileSettings.GetTTStretchTime", GetStretch);
    rt.vm.register_native("TdGame.TdProfileSettings.GetTTStretchTotalTimeOnly", GetStretchTotal);
    rt.vm.register_native("TdGame.TdProfileSettings.ResetKeysToDefault", NoKeys);
    rt.vm.register_native("TdGame.TdProfileSettings.SetToDefaults", GameSetToDefaults);
    rt.vm.register_native("TdGame.TdGameEngine.GetLanguage", GetLanguage);
}

}  // namespace amr::ui
