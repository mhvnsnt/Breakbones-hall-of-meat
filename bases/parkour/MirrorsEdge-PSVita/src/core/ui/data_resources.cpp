// Lists that the configuration fills: the maps and their checkpoints, the items of the menus, the unlocks...
// "[TdGame.UIDataStore_TdGameData] ElementProviderTypes=(ProviderTag="TdMaps",...)" names a class, and each
// section "[SP01a UIDataProvider_TdMaps]" of its configuration is one row.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "core/config.h"
#include "core/me_menus.h"
#include "core/ui/data.h"
#include "core/ui/text_property.h"
#include "core/world.h"

namespace amr::ui {

namespace {

// Script properties can be byte-aligned. Only the descriptor is copied,
// the storage remains owned by the VM.
void set_script_text(uint8_t* address, const std::string& text) {
    ScriptArray value;
    std::memcpy(&value, address, sizeof value);
    str_set(value, text);
    std::memcpy(address, &value, sizeof value);
}

struct Rows {
    Name tag;
    std::vector<Object*> list;
};

// UIDataStore_GameResource.ListElementProviders is a native map of the PC. The objects belong to the store.
std::unordered_map<const Object*, std::vector<Rows>>& resources() {
    static std::unordered_map<const Object*, std::vector<Rows>> all;
    return all;
}
// 00cd46c0
const std::vector<Object*>* rows_of(const Object* store, const std::string& field) {
    const auto it = resources().find(store);
    if (it == resources().end()) return nullptr;
    for (const auto& rows : it->second)
        if (same_text(names().str(rows.tag), field)) return &rows.list;
    return nullptr;
}

std::string text_of(const apt::Value& value) {
    if (!value.property || !value.data) return {};
    char out[32];
    switch (value.property->pk) {
    case PropKind::Str: return str_get(value.as<ScriptArray>(PropKind::Str));
    case PropKind::Name: return names().str(value.as<Name>(PropKind::Name));
    case PropKind::Int: return std::to_string(value.as<int32_t>(PropKind::Int));
    case PropKind::Bool: return value.flag() ? "True" : "False";
    case PropKind::Byte:  // 01156040, which does not know the last name, the _MAX of the list
        if (const auto* list = value.property->ref; list && list->kind == ObjKind::Enum) {
            const auto& all = static_cast<const Enum*>(list)->values;
            return size_t(*value.data) + 1 < all.size() ? names().str(all[*value.data]) : "(INVALID)";
        }
        return std::to_string(int(*value.data));
    case PropKind::Object:  // 0115abd0
        return value.object() ? names().str(value.object()->cls->name) + "'" + value.object()->path() + "'" : "None";
    case PropKind::Float:
        std::snprintf(out, sizeof out, "%f", double(value.as<float>(PropKind::Float)));
        return out;
    default: return {};
    }
}

// One row: its properties by name.
class Resource : public Provider {
public:
    // 00cb5d40 with the ComplexPropertyTypes that every class of rows has.
    static bool shown(const Property* p) {
        return p->pk != PropKind::Struct && p->pk != PropKind::Map && p->pk != PropKind::Array && p->pk != PropKind::Delegate;
    }

    // 00ccdde0
    void fields(Runtime&, Object* self, std::vector<Field>& out) const override {
        // The properties of the class itself, then those of the classes above it, down to UIResourceDataProvider.
        for (auto* type = self->cls; type; type = type->super_class()) {
            for (const auto* p : type->own_props)
                if (shown(p)) out.push_back({names().str(p->name), FieldType::Property, {}});
            if (same_text(names().str(type->name), "UIResourceDataProvider")) break;
        }
    }
    // 00cb36b0
    bool get(Runtime& rt, Object* self, const std::string& field, int32_t, FieldValue& out) const override {
        return !field.empty() && !same_text(field, "None") && cell(rt, self, field, 0, names().make_split(field), out);
    }
    void tags(Runtime& rt, Object* self, const std::string&, std::vector<Name>& out) const override {
        std::vector<Field> all;
        fields(rt, self, all);
        for (const auto& field : all) out.push_back(names().make_split(field.name));
    }
    // 00ccd9b0
    bool cell(Runtime&, Object* self, const std::string&, int32_t, Name tag, FieldValue& out) const override {
        const auto value = property_named(self, std::string(names().str(tag)));
        if (!value.data || !shown(value.property)) return false;
        out.type = FieldType::Property;
        out.set = true;
        if (value.property->pk == PropKind::Object && value.property->ref && value.property->ref->kind == ObjKind::Class)
            for (auto* type = static_cast<const Class*>(value.property->ref); type; type = type->super_class())
                if (names().str(type->name) == "Surface") {
                    out.image = value.object();
                    return true;
                }
        out.text = text_of(value);
        return true;
    }
};

class Resources : public Provider {
public:
    // 00ccf8b0, then 00cd13d0
    void initialize(Runtime& rt, Object* self) const override {
        auto& all = resources()[self];
        all.clear();
        const auto* db = rt.world.game_config();
        const auto types = apt::property(self, "ElementProviderTypes");
        for (int32_t i = 0; i < types.array().num; ++i) {
            const auto entry = types.element(i);
            auto* type = rt.world.linker().find_class(str_get(entry.field("ProviderClassName").as<ScriptArray>(PropKind::Str)));
            if (!type) continue;
            if (const auto slot = entry.field("ProviderClass"); slot.data)
                std::memcpy(const_cast<uint8_t*>(slot.data), &type, sizeof type);
            Rows rows{entry.field("ProviderTag").as<Name>(PropKind::Name), {}};
            const auto* file = db ? db->file_for_config(names().str(type->config_name)) : nullptr;
            const std::string kind = names().str(type->name);
            if (file)
                for (const auto& section : file->sections) {  // 0113e450: the order of the file, cut at the first blank
                    const size_t cut = section.name.find(' ');
                    if (cut == std::string::npos || !same_text(section.name.substr(cut + 1), kind)) continue;
                    const auto name = section.name.substr(0, cut);
                    if (name.empty() || same_text(name, "None")) continue;
                    auto* row = rt.vm.new_object(type, self, names().make_split(name));
                    if (!row) continue;
                    apply_object_config(rt.world.linker(), *db, row, name);
                    provider(row).initialize(rt, row);
                    rows.list.push_back(row);
                }
            all.push_back(std::move(rows));
        }
    }
    // 00cd1b80
    void fields(Runtime&, Object* self, std::vector<Field>& out) const override {
        const auto it = resources().find(self);
        if (it == resources().end()) return;
        for (const auto& rows : it->second)
            out.push_back({names().str(rows.tag), FieldType::ProviderCollection, rows.list});
    }
    // 00cd50e0
    Object* resolve_list(Runtime&, Object* self, const std::string& field) const override {
        return rows_of(self, field) ? self : nullptr;
    }
    void tags(Runtime& rt, Object* self, const std::string& field, std::vector<Name>& out) const override {
        if (const auto* list = rows_of(self, field); list && !list->empty())
            provider(list->front()).tags(rt, list->front(), field, out);
    }
    // 00cd1890
    bool rows(Runtime&, Object* self, const std::string& field, std::vector<int32_t>& out) const override {
        const auto* list = rows_of(self, field);
        if (!list) return false;
        for (size_t i = 0; i < list->size(); ++i) out.push_back(int32_t(i));
        return true;
    }
    // 00cd19e0
    bool enabled(Runtime& rt, Object* self, const std::string& field, int32_t row) const override {
        const auto* list = rows_of(self, field);
        if (!list || row < 0 || size_t(row) >= list->size()) return false;
        bool off = false;
        rt.world.event_parms(list->at(size_t(row)), "IsProviderDisabled", [](Function*, uint8_t*) {},
                             [&](Function* fn, const uint8_t* parms) {
            for (const auto* p : fn->own_props)
                if (p->pk == PropKind::Bool && (p->prop_flags & CPF_ReturnParm) != 0) off = bool_get(p, parms + p->offset);
        });
        return !off;
    }
    bool cell(Runtime& rt, Object* self, const std::string& field, int32_t row, Name tag, FieldValue& out) const override {
        const auto* list = rows_of(self, field);
        if (!list || row < 0 || size_t(row) >= list->size()) return false;
        auto* one = list->at(size_t(row));
        return provider(one).cell(rt, one, field, row, tag, out);
    }
};

// ---- the races ----

// A row of the race menus: UIDataProvider_TdTimeTrialStretch and UIDataProvider_TdLevelRaceStretch.
class Stretch : public Resource {
    bool trial_;

public:
    explicit Stretch(bool trial) : trial_(trial) {}
    bool cell(Runtime& rt, Object* self, const std::string& field, int32_t row, Name tag, FieldValue& out) const override;  // 0129cb10, 0128a6f0
};

class TimeTrials : public Resources {
    static const Object* result_of(const Object* self) {
        const auto* online = apt::property(self, "TTOnlineResult").object();
        return online ? online : apt::property(self, "TTOfflineResult").object();
    }
    static std::string number(const apt::Value& data, const char* name) {
        return std::to_string(data.field(name).as<int32_t>(PropKind::Int));
    }
    // What a TTData or a TTDataLight says. False without such data.
    static bool of_data(Runtime& rt, const apt::Value& data, const std::string& field, FieldValue& out) {
        if (!data.data) return false;
        out.type = FieldType::Property;
        out.set = true;
        if (same_text(field, "PlayerName")) out.text = text_of(data.field("PlayerName"));
        else if (same_text(field, "TotalRating")) out.text = number(data, "TotalRating");
        else if (same_text(field, "TotalTime")) {
            const float time = data.field("TotalTime").as<float>(PropKind::Float);
            out.text = time < 3599.99f ? race_time(time) : rt.localize("TdTimeTrial", "UndefinedTime", "TdGameUI");
        }
        return true;
    }
    // 012979c0. The first of the records that this run has beaten.
    static bool special(Runtime& rt, Object* self, const std::string& markup, FieldValue& out) {
        std::string rest = markup, first;
        if (cut_provider(rest, first)) cut_index(first);
        if (const auto* result = first.find("Result") != std::string::npos ? result_of(self) : nullptr) {
            static const struct { const char *flag, *text, *record, *data; } beaten[] = {
                {"bBeatWorldRecord", "WorldWinText", "WorldRecord", "WorldsBest"},
                {"bBeatWorldMonthlyRecord", "WorldMonthlyWinText", "WorldRecord", "WorldsMonthlyBest"},
                {"bBeatWorldWeeklyRecord", "WorldWeeklyWinText", "WorldRecord", "WorldsWeeklyBest"},
                {"bBeatFriendsRecord", "FriendWinText", "FriendRecord", "FriendsBest"},
                {"bBeatPersonalRecord", "PersonalWinText", "OldRecord", "OldPlayerBest"},
                {"bBeatTargetTime", "TargetWinText", "TargetRecord", "TargetTime"},
                {nullptr, nullptr, "TargetRecord", "TargetTime"}};
            const auto* best = beaten;
            while (best->flag && !apt::property(result, best->flag).flag()) ++best;
            if (same_text(first, "ResultString") || same_text(first, "ResultTimeDesc")) {
                const char* key = same_text(first, "ResultString") ? best->text : best->record;
                if (key) out.text = rt.localize("TdNewRecord", key, "TdGameUI"), out.set = true;
                return true;
            }
            static const std::pair<const char*, const char*> datas[] = {
                {"TargetResult", "TargetTime"}, {"WorldsBestResult", "WorldsBest"}, {"FriendsBestResult", "FriendsBest"},
                {"PlayerBestResult", "OldPlayerBest"}, {"OldRecordResult", nullptr}, {"CurrentResult", "CurrentTime"}};
            for (const auto& [name, data] : datas)
                if (same_text(first, name)) return of_data(rt, apt::property(result, data ? data : best->data), rest, out);
            return false;
        }
        if (first.find("Result") != std::string::npos) return false;
        if (first.find("TimeData") != std::string::npos) {
            const auto all = apt::property(self, "ProviderData");
            const int32_t now = get_int(self, "CurrentStretchId");
            if (now >= all.field("PlayerBest").array().num) return false;
            for (const auto& [name, data] : {std::pair("PlayerBestTimeData", "PlayerBest"), std::pair("WorldBestTimeData", "WorldsBest"),
                                             std::pair("FriendBestTimeData", "FriendsBest")})
                if (same_text(first, name)) return of_data(rt, all.field(data).element(now), rest, out);
            return false;
        }
        if (!same_text(first, "CurrentTrack")) return false;
        std::string tag;
        cut_provider(rest, tag);
        const auto* rows = rows_of(self, tag);
        const int32_t row = get_int(self, "CurrentStretchProviderIndex");
        if (tag.empty() || rest.empty() || !rows || row < 0 || size_t(row) >= rows->size()) return false;
        auto* one = rows->at(size_t(row));
        provider(one).cell(rt, one, tag, row, names().make_split(rest), out);
        return true;  // whatever the row answers
    }

public:
    bool sorts(const std::string& field) const override { return !same_text(field, "TdLevelRaceStretches"); }  // 01297960
    bool parse(Runtime& rt, Object* self, const std::string& markup, Target& out) const override {
        std::string rest = markup, first;
        cut_provider(rest, first);
        if (first.find("Result") == std::string::npos && first.find("TimeData") == std::string::npos && !same_text(first, "CurrentTrack"))
            return Resources::parse(rt, self, markup, out);
        out = {self, markup, -1};
        return true;
    }
    bool get(Runtime& rt, Object* self, const std::string& field, int32_t index, FieldValue& out) const override {
        return special(rt, self, field, out) || Resources::get(rt, self, field, index, out);
    }

    static const Object* row(const Object* self, Name tag, int32_t index) {
        const auto* rows = rows_of(self, names().str(tag));
        return rows && index >= 0 && size_t(index) < rows->size() ? rows->at(size_t(index)) : nullptr;
    }
    // 01286340
    static int32_t id_of(const Object* self, Name stretch) {
        const auto all = apt::property(self, "StretchIdMapping");
        for (int32_t i = 0; i < all.array().num; ++i)
            if (all.element(i).as<Name>(PropKind::Name) == stretch) return i;
        return -1;
    }
    static Name name_of(const Object* row) { return apt::property(row, "StretchNameId").as<Name>(PropKind::Name); }
};

// 0129c960: the bit of the race in the setting 1150 of the player.
bool race_open(Runtime& rt, const Object* row) {
    auto* store = find_store(rt.stores, "OnlinePlayerData");
    auto* shown = store ? rt.world.get_object(store, "ProfileProvider") : nullptr;
    auto* profile = shown ? rt.world.get_object(shown, "Profile") : nullptr;
    const auto* races = find_store(rt.stores, "TdTimeTrialData");
    int32_t open = 0;
    if (!profile || !races || !setting_whole(profile, 1150, open)) return false;
    return (uint32_t(open) >> (uint32_t(TimeTrials::id_of(races, TimeTrials::name_of(row)) - 1) & 31u) & 1u) != 0;
}

bool Stretch::cell(Runtime& rt, Object* self, const std::string& field, int32_t row, Name tag, FieldValue& out) const {
    const auto name = names().str(tag);
    const auto say = [&](const std::string& text) {
        out.type = FieldType::Property;
        out.text = text;
        return out.set = true;
    };
    const auto time = [&](const char* which) { return apt::property(self, which).as<float>(PropKind::Float); };
    if (same_text(name, "FormattedQualifyingTime")) {
        say(race_time(time("QualifyingTime")));
        return false;  // the PC program writes the text and answers no
    }
    if (same_text(name, "FriendlyNameWLock")) {
        if (!Resource::cell(rt, self, field, row, names().make("FriendlyName"), out)) return false;
        if (trial_ && !race_open(rt, self)) out.text += " <Strings:TdGameUI.TdSymbols.Locked>";
        return true;
    }
    if (trial_ && same_text(name, "Image")) {
        if (auto* images = find_store(rt.stores, "Images"))
            if (const auto& ops = rt.store_ops(images); ops.get) ops.get(rt, images, get_text(self, "ImageMarkup"), out);
        return true;
    }
    if (!trial_ || !same_text(name, "StretchFlags")) return Resource::cell(rt, self, field, row, tag, out);
    auto* races = find_store(rt.stores, "TdTimeTrialData");
    if (!races) return say("Editor");
    const auto best = apt::property(races, "ProviderData").field("AllPersonalBestTimes").element(
        TimeTrials::id_of(races, TimeTrials::name_of(self)));
    if (!best.data) return say("Error");
    const float mine = best.as<float>(PropKind::Float);
    const char* sign = mine < 0.f                    ? "Locked"
                       : mine < time("Rating3Time") ? "Star_3"
                       : mine < time("Rating2Time") ? "Star_2"
                       : mine < time("Rating1Time") ? "Star"
                                                    : "UnLocked";
    return say(std::string("<Strings:TdGameUI.TdSymbols.") + sign + ">");
}

// ---- the maps of the story ----

const apt::Value checkpoint(const Object* store, int32_t map, int32_t index) {
    const auto* maps = rows_of(store, "TdMaps");
    if (!maps || map < 0 || size_t(map) >= maps->size()) return {};
    return apt::property(maps->at(size_t(map)), "Checkpoints").element(index);
}
}  // namespace

// 012d9ae0
std::string race_time(float seconds) {
    seconds = std::fabs(seconds);
    const int32_t whole = int32_t(seconds);
    char text[48];
    std::snprintf(text, sizeof text, "%02d:%02d:%02d", whole / 60, whole % 60,
                  int(std::lrintf(float((double(seconds) - whole) * 100.0))));
    return text;
}

int32_t checkpoint_count(const Object* store, int32_t map) {
    const auto* maps = rows_of(store, "TdMaps");
    return maps && map >= 0 && size_t(map) < maps->size()
        ? apt::property(maps->at(size_t(map)), "Checkpoints").array().num : 0;
}
std::string map_text(const Object* store, int32_t map, const char* name) {
    const auto* maps = rows_of(store, "TdMaps");
    return maps && map >= 0 && size_t(map) < maps->size() ? get_text(maps->at(size_t(map)), name) : std::string();
}
std::string checkpoint_text(const Object* store, int32_t index, const char* name) {
    return text_of(checkpoint(store, get_int(store, "CurrentMapForCheckpoints"), index).field(name));
}

namespace {

class GameData : public Resources {
    static bool points(const std::string& field) { return same_text(field, "CheckpointsForMap"); }

    // 01286d70
    void fields(Runtime& rt, Object* self, std::vector<Field>& out) const override {
        Resources::fields(rt, self, out);
        out.push_back({"CurrentMap", FieldType::Property, {}});
        out.push_back({"SkipTitleScreen", FieldType::Property, {}});
        out.push_back({"CurrentMapForCheckpoints", FieldType::Collection, {}});  // a number, and still said to be a list
        out.push_back({"CheckpointsForMap", FieldType::Collection, {}});
    }
    // 01293e10
    bool get(Runtime& rt, Object* self, const std::string& field, int32_t index, FieldValue& out) const override {
        const auto* maps = rows_of(self, "TdMaps");
        const int32_t map = get_int(self, "CurrentMap");
        if (same_text(field, "CurrentMap") && maps && map >= 0 && size_t(map) < maps->size()) out.text = map_text(self, map, "MapName");
        else if (same_text(field, "CurrentMapForCheckpoints")) out.text = std::to_string(get_int(self, "CurrentMapForCheckpoints"));
        else if (same_text(field, "SkipTitleScreen")) out.text = std::to_string(get_int(self, "SkipTitleScreen"));
        else return Resources::get(rt, self, field, index, out);
        out.type = FieldType::Property;
        out.set = true;
        return true;
    }
    // 0128f980
    bool set(Runtime&, Object* self, const std::string& field, int32_t, const FieldValue& value) const override {
        for (const char* name : {"CurrentMap", "CurrentMapForCheckpoints", "SkipTitleScreen"})
            if (same_text(field, name) && !value.text.empty()) {
                set_int(self, name, int32_t(std::strtol(value.text.c_str(), nullptr, 10)));
                return true;
            }
        return false;
    }
    Object* resolve_list(Runtime& rt, Object* self, const std::string& field) const override {
        return points(field) ? self : Resources::resolve_list(rt, self, field);
    }
    void tags(Runtime& rt, Object* self, const std::string& field, std::vector<Name>& out) const override {
        if (!points(field)) return Resources::tags(rt, self, field, out);
        out.push_back(names().make("CheckpointFriendlyName"));
        out.push_back(names().make("CheckpointImageMarkup"));
    }
    // 01294280
    bool rows(Runtime& rt, Object* self, const std::string& field, std::vector<int32_t>& out) const override {
        if (points(field)) {
            const int32_t count = checkpoint_count(self, get_int(self, "CurrentMapForCheckpoints"));
            for (int32_t i = 0; i < count; ++i) out.push_back(i);
            return true;
        }
        std::vector<int32_t> all;
        if (!Resources::rows(rt, self, field, all)) return false;
        for (const int32_t row : all)
            if (!same_text(field, "TdMaps") || open(rt, self, field, row)) out.push_back(row);
        return true;
    }
    // 0129ab60
    bool enabled(Runtime& rt, Object* self, const std::string& field, int32_t row) const override {
        return points(field) || open(rt, self, field, row);
    }
    // 01294610
    bool cell(Runtime& rt, Object* self, const std::string& field, int32_t row, Name tag, FieldValue& out) const override {
        if (!points(field)) return Resources::cell(rt, self, field, row, tag, out);
        const auto point = checkpoint(self, get_int(self, "CurrentMapForCheckpoints"), row);
        const auto name = names().str(tag);
        if (!point.data || (!same_text(name, "CheckpointFriendlyName") && !same_text(name, "CheckpointImageMarkup"))) return false;
        out.type = FieldType::Property;
        out.text = text_of(point.field(name.c_str()));
        out.set = true;
        return true;
    }

    // 0129ab00: the script of the store looks at the profile, for a map that is not reached yet.
    static bool open(Runtime& rt, Object* self, const std::string& field, int32_t row) {
        if (me_vita_settings && me_extra_chapter(kMeChapterPolicy, field, me_vita_settings->installed, row))
            return true;
        const Name name = names().make_split(field);
        bool yes = false;
        rt.world.event_parms(self, "IsElementEnabled", [&](Function* fn, uint8_t* parms) {
            for (const auto* p : fn->own_props) {
                if ((p->prop_flags & CPF_Parm) == 0 || (p->prop_flags & CPF_ReturnParm) != 0) continue;
                if (p->pk == PropKind::Name) std::memcpy(parms + p->offset, &name, sizeof name);
                if (p->pk == PropKind::Int) std::memcpy(parms + p->offset, &row, sizeof row);
            }
        }, [&](Function* fn, const uint8_t* parms) {
            for (const auto* p : fn->own_props)
                if (p->pk == PropKind::Bool && (p->prop_flags & CPF_ReturnParm) != 0) yes = bool_get(p, parms + p->offset);
        });
        return yes;
    }
};

// ---- lists that depend on the profile ----

// The setting 1001 of the player: bit n is the row n of the maps.
int32_t open_levels(Runtime& rt) {
    auto* store = find_store(rt.stores, "OnlinePlayerData");
    auto* shown = store ? rt.world.get_object(store, "ProfileProvider") : nullptr;
    auto* profile = shown ? rt.world.get_object(shown, "Profile") : nullptr;
    int32_t open = 0;
    return profile && setting_whole(profile, 1001, open) ? open : 0;
}

// Lists with another name than the rows that they show.
class Renamed : public Resources {
protected:
    virtual const char* source(const std::string& field) const = 0;  // null: not one of them

    Object* resolve_list(Runtime& rt, Object* self, const std::string& field) const override {
        return source(field) ? self : Resources::resolve_list(rt, self, field);
    }
    void tags(Runtime& rt, Object* self, const std::string& field, std::vector<Name>& out) const override {
        Resources::tags(rt, self, source(field) ? source(field) : field, out);
    }
    bool enabled(Runtime& rt, Object* self, const std::string& field, int32_t row) const override {
        const Name name = names().make_split(field);
        bool yes = false;
        rt.world.event_parms(self, "IsElementEnabled", [&](Function* fn, uint8_t* parms) {
            for (const auto* p : fn->own_props) {
                if ((p->prop_flags & CPF_Parm) == 0 || (p->prop_flags & CPF_ReturnParm) != 0) continue;
                if (p->pk == PropKind::Name) std::memcpy(parms + p->offset, &name, sizeof name);
                if (p->pk == PropKind::Int) std::memcpy(parms + p->offset, &row, sizeof row);
            }
        }, [&](Function* fn, const uint8_t* parms) {
            for (const auto* p : fn->own_props)
                if (p->pk == PropKind::Bool && (p->prop_flags & CPF_ReturnParm) != 0) yes = bool_get(p, parms + p->offset);
        });
        return yes;
    }
    bool cell(Runtime& rt, Object* self, const std::string& field, int32_t row, Name tag, FieldValue& out) const override {
        return Resources::cell(rt, self, source(field) ? source(field) : field, row, tag, out);
    }
};

class Unlocks : public Renamed {
    const char* source(const std::string& field) const override {
        return same_text(field, "UnlockedArtwork")  ? "TdArtworkUnlocks"
               : same_text(field, "UnlockedVideos") ? "TdVideoUnlocks"
               : same_text(field, "UnlockedMusic")  ? "TdMusicUnlocks" : nullptr;
    }
    // 01288780
    void fields(Runtime& rt, Object* self, std::vector<Field>& out) const override {
        Resources::fields(rt, self, out);
        for (const char* name : {"UnlockedArtwork", "UnlockedVideos", "UnlockedMusic"}) out.push_back({name, FieldType::Collection, {}});
    }
    // 01299c80
    bool rows(Runtime& rt, Object* self, const std::string& field, std::vector<int32_t>& out) const override {
        const int32_t open = open_levels(rt);  // by either name, only the open ones
        if (const auto* list = rows_of(self, source(field) ? source(field) : field))
            for (size_t i = 0; i < list->size(); ++i)
                if (me_bonus_unlocked(uint32_t(open), get_int(list->at(i), "LevelId"))) out.push_back(int32_t(i));
        return true;
    }
};

// 01299540
const Object* current_objective(const Object* self, const std::string& field) {
    const auto* list = rows_of(self, field);
    const int32_t current = get_int(self, "CurrentObjectiveIndex");
    if (!list || current < 0 || size_t(current) >= list->size()) return nullptr;
    return apt::is_a(list->at(size_t(current)), "UIDataProvider_TdGameObjectiveProvider") ? list->at(size_t(current)) : nullptr;
}

class Objectives : public Renamed {
    const char* source(const std::string& field) const override {
        return same_text(field, "FinishedObjectives") ? "Objectives" : same_text(field, "FinishedChallenges") ? "Challenges" : nullptr;
    }
    // 012881e0
    void fields(Runtime& rt, Object* self, std::vector<Field>& out) const override {
        Resources::fields(rt, self, out);
        for (const char* name : {"CurrentObjectiveFriendlyName", "CurrentObjectiveDescription", "CurrentObjectiveImage",
                                 "CurrentChallengeFriendlyName", "CurrentChallengeDescription", "CurrentChallengeImage"})
            out.push_back({name, FieldType::Property, {}});
        for (const char* name : {"FinishedObjectives", "FinishedChallenges"}) out.push_back({name, FieldType::Collection, {}});
    }
    // 012883e0
    bool get(Runtime& rt, Object* self, const std::string& field, int32_t, FieldValue& out) const override {
        for (const bool challenge : {false, true}) {
            const std::string start = challenge ? "CurrentChallenge" : "CurrentObjective";
            if (!same_text(field.substr(0, start.size()), start)) continue;
            const auto* one = current_objective(self, challenge ? "Challenges" : "Objectives");
            const std::string rest = field.substr(start.size());
            if (same_text(rest, "Image")) {
                if (one) rt.read("<Images:" + get_text(one, "ImagePath") + ">", nullptr, out);
            } else if (same_text(rest, "FriendlyName") || same_text(rest, "Description")) {
                out.text = one ? get_text(one, rest.c_str()) : std::string();
            } else {
                return false;
            }
            out.set = true;
            return true;
        }
        return false;
    }
    // The number of challenges is the last one reached, even past the end: objectives move the same counter.
    // 01299070
    int32_t count(Runtime& rt, Object* self, const std::string& field) const override {
        if (same_text(field, "FinishedChallenges") && !(open_levels(rt) & 1)) return get_int(self, "LastReachedChallengeIndex");
        return Renamed::count(rt, self, field);
    }
    // 0129a4f0
    bool rows(Runtime& rt, Object* self, const std::string& field, std::vector<int32_t>& out) const override {
        if (!source(field)) return Resources::rows(rt, self, field, out);
        const auto* list = rows_of(self, source(field));
        const int32_t all = list ? int32_t(list->size()) : 0;
        int32_t count = get_int(self, "CurrentObjectiveIndex");
        const bool challenges = same_text(field, "FinishedChallenges");
        if (challenges)  // the training is over: all of them
            count = open_levels(rt) & 1 ? all : std::min(all, get_int(self, "LastReachedChallengeIndex"));
        else if (count >= all) count = 0;
        const char* type = challenges ? "UIDataProvider_TdChallengeObjectiveProvider" : "UIDataProvider_TdGameObjectiveProvider";
        for (int32_t i = 0; i < count; ++i)
            if (apt::is_a(list->at(size_t(i)), type)) out.push_back(i);
        return true;
    }
};

// The menu that a scene fills by itself: UIDataStore_TdMiniMenuData.MenuScene, TdUIScene_MiniMenu.Options.
class MiniMenu : public Resources {
    static apt::Value options(Runtime& rt, const Object* self) {
        const auto* scene = rt.world.get_object(const_cast<Object*>(self), "MenuScene");
        return scene ? apt::property(scene, "Options") : apt::Value{};
    }
    // 01287000
    void fields(Runtime&, Object*, std::vector<Field>& out) const override {
        out.push_back({"PlayerMenu", FieldType::Collection, {}});
    }
    Object* resolve_list(Runtime&, Object* self, const std::string&) const override { return self; }  // 01289d60
    // 01289cc0
    void tags(Runtime&, Object*, const std::string&, std::vector<Name>& out) const override {
        out.push_back(names().make("PlayerMenu"));
    }
    // 01287050
    bool rows(Runtime& rt, Object* self, const std::string&, std::vector<int32_t>& out) const override {
        const auto list = options(rt, self);
        for (int32_t i = 0; list.data && i < list.array().num; ++i) out.push_back(i);
        return true;
    }
    bool enabled(Runtime&, Object*, const std::string&, int32_t) const override { return true; }  // 012846f0
    // 01287120
    bool cell(Runtime& rt, Object* self, const std::string&, int32_t row, Name, FieldValue& out) const override {
        const auto one = options(rt, self).element(row);
        const auto* db = rt.world.game_config();
        if (!one.data || !db) return false;
        out.type = FieldType::Property;
        out.text = localize(*db, "TdMiniMenu", text_of(one), "TdGameUI");
        out.set = true;
        return true;
    }
};

// ---- the script natives of the maps ----

#define TEXT(value) do { const std::string text = (value); if (r) put_str(r, text); } while (0)

// 012948c0
void MapIndexFromFile(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const auto want = vm.get_str(f);
    vm.finish(f);
    int32_t found = -1;
    if (const auto* maps = rows_of(self, "TdMaps"))
        for (size_t i = 0; i < maps->size(); ++i)
            if (same_text(get_text(maps->at(i), "Filename"), want)) found = int32_t(i);
    if (r) put_int(r, found);
}
// 01294c40
void FileFromMap(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t map = vm.get_int(f);
    vm.finish(f);
    TEXT(map_text(self, map, "Filename"));
}
// 01294d30
void NameFromMap(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t map = vm.get_int(f);
    vm.finish(f);
    TEXT(map_text(self, map, "MapName"));
}
// 01295730
void MapCheckpoints(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t map = vm.get_int(f);
    vm.finish(f);
    if (r) put_int(r, checkpoint_count(self, map));
}
// 01295a20
void CheckpointName(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t index = vm.get_int(f);
    vm.finish(f);
    TEXT(text_of(checkpoint(self, get_int(self, "CurrentMapForCheckpoints"), index).field("CheckpointName")));
}
// 01295b30
void CheckpointNameOfMap(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t map = vm.get_int(f), index = vm.get_int(f);
    vm.finish(f);
    TEXT(text_of(checkpoint(self, map, index).field("CheckpointName")));
}
// 01295c40
void CheckpointImage(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t index = vm.get_int(f);
    vm.finish(f);
    TEXT(text_of(checkpoint(self, get_int(self, "CurrentMapForCheckpoints"), index).field("CheckpointImageMarkup")));
}

// ---- TdStringList ----

class StringList : public Provider {
public:
    // 01286520
    static int32_t find(const Object* self, const std::string& field) {
        const auto list = apt::property(self, "StringData");
        for (int32_t i = 0; i < list.array().num; ++i)
            if (same_text(names().str(list.element(i).field("Tag").as<Name>(PropKind::Name)), field)) return i;
        return -1;
    }
    // 012880e0
    static int32_t find_text(const Object* self, const std::string& field, const std::string& text) {
        const auto list = apt::property(self, "StringData").element(find(self, field)).field("Strings");
        for (int32_t i = 0; i < list.array().num; ++i)
            if (same_text(text_of(list.element(i)), text)) return i;
        return -1;
    }

private:
    static apt::Value entry(const Object* self, const std::string& field) {
        return apt::property(self, "StringData").element(find(self, field));
    }
    // 01288010
    void fields(Runtime&, Object* self, std::vector<Field>& out) const override {
        const auto list = apt::property(self, "StringData");
        for (int32_t i = 0; i < list.array().num; ++i)
            out.push_back({text_of(list.element(i).field("Tag")), FieldType::Collection, {}});
    }
    // 0128b430
    bool get(Runtime&, Object* self, const std::string& field, int32_t, FieldValue& out) const override {
        const auto one = entry(self, field);
        if (!one.data) return false;
        out.type = FieldType::Property;
        out.text = text_of(one.field("CurrentValue"));
        out.set = true;
        if (!out.text.empty())
            if (const int32_t row = find_text(self, field, out.text); row >= 0) out.rows.push_back(row);
        return true;
    }
    // 0128b530
    bool set(Runtime&, Object* self, const std::string& field, int32_t, const FieldValue& value) const override {
        const auto one = entry(self, field);
        if (!one.data) return false;
        std::string text = value.text;
        if (!value.rows.empty()) {
            const auto chosen = one.field("Strings").element(value.rows[0]);
            if (!chosen.data) return false;
            text = text_of(chosen);
        } else if (text.empty()) {
            return false;
        }
        set_script_text(const_cast<uint8_t*>(one.field("CurrentValue").data), text);
        return true;
    }
    Object* resolve_list(Runtime&, Object* self, const std::string&) const override { return self; }  // 0128b400
    // 0128b390
    bool rows(Runtime&, Object* self, const std::string& field, std::vector<int32_t>& out) const override {
        const auto one = entry(self, field);
        for (int32_t i = 0; i < one.field("Strings").array().num; ++i) out.push_back(i);
        return one.data != nullptr;
    }
    // 012865b0
    bool cell(Runtime&, Object* self, const std::string&, int32_t row, Name tag, FieldValue& out) const override {
        const auto text = entry(self, names().str(tag)).field("Strings").element(row);
        if (!text.data) return false;
        out.type = FieldType::Property;
        out.text = text_of(text);
        out.set = true;
        return true;
    }
};
void FindText(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name field = vm.get_name(f);
    const auto text = vm.get_str(f);
    vm.finish(f);
    if (r) put_int(r, StringList::find_text(self, names().str(field), text));
}
void FieldIndex(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name field = vm.get_name(f);
    vm.finish(f);
    if (r) put_int(r, StringList::find(self, names().str(field)));
}

// ---- the script natives of the lists ----

// 012845d0
void ProviderCount(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name field = vm.get_name(f);
    const bool all = vm.get_bool(f);
    vm.finish(f);
    int32_t count = 0;
    if (all) {
        if (const auto* list = rows_of(self, names().str(field))) count = int32_t(list->size());
    } else if (auto* rt = data_runtime()) {
        count = provider(self).count(*rt, self, names().str(field));
    }
    if (r) put_int(r, count);
}
// 0128d460
void ProviderText(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name field = vm.get_name(f), tag = vm.get_name(f);
    const int32_t row = vm.get_int(f);
    alignas(8) uint8_t room[16] = {};
    auto* out = vm.get_ref(f, room);
    vm.finish(f);
    FieldValue value;
    const uint32_t found = data_runtime() && provider(self).cell(*data_runtime(), self, names().str(field), row, tag, value);
    if (found) set_script_text(out, value.text);
    if (r) std::memcpy(r, &found, sizeof found);
}

// 01286060
void ProviderValue(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name field = vm.get_name(f), tag = vm.get_name(f);
    const int32_t row = vm.get_int(f);
    alignas(8) uint8_t room[256] = {};
    auto* out = vm.get_ref(f, room);
    vm.finish(f);
    FieldValue value;
    const uint32_t found = data_runtime() && provider(self).cell(*data_runtime(), self, names().str(field), row, tag, value);
    if (found || value.set) give_value(vm, "TdGame.UIDataStore_TdGameResource.GetValueFromProviderSet", out, tag, value);
    if (r) std::memcpy(r, &found, sizeof found);
}

// 0129f220, a function of the page of the pad: every key binding, behind what the list holds
void KeyBindingsData(Vm& vm, Frame& f, Object*, uint8_t* r) {
    ScriptArray room{};
    auto* address = vm.get_ref(f, reinterpret_cast<uint8_t*>(&room));
    vm.finish(f);
    ScriptArray out;
    std::memcpy(&out, address, sizeof out);
    auto* rt = data_runtime();
    auto* store = rt ? find_store(rt->stores, "GameResources") : nullptr;
    if (const auto* list = store ? rows_of(store, "KeyBindings") : nullptr)
        for (auto* one : *list) {
            if (!apt::is_a(one, "UIDataProvider_TdKeyBinding")) continue;
            array_resize(out, out.num + 1, sizeof one);
            static_cast<Object**>(out.data)[out.num - 1] = one;
        }
    std::memcpy(address, &out, sizeof out);
    const uint32_t any = out.num > 0;
    if (r) std::memcpy(r, &any, sizeof any);
}

// ---- the objectives ----

// 01284a90
void FinishedCount(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name field = vm.get_name(f);
    vm.finish(f);
    if (r) put_int(r, data_runtime() ? provider(self).count(*data_runtime(), self, names().str(field)) : 0);
}
// 01299600: every step before the current one is finished, the others are not.
void update_objectives(World& world, Object* self, const std::string& field) {
    bool done = true;
    if (const auto* list = rows_of(self, field))
        for (size_t i = 0; i < list->size(); ++i) {
            auto* one = list->at(i);
            if (!apt::is_a(one, "UIDataProvider_TdGameObjectiveProvider")) continue;
            const auto steps = apt::property(one, "SubObjectives");
            for (int32_t j = 0; j < steps.array().num; ++j) {
                if (int32_t(i) == get_int(self, "CurrentObjectiveIndex") && j == get_int(one, "CurrentActiveSubObjectiveIndex")) done = false;
                const auto mark = steps.element(j).field("bIsFinished");
                bool_set(mark.property, const_cast<uint8_t*>(mark.data), done);
            }
        }
    const int32_t nowhere = -1;
    world.event_parms(self, "RefreshSubscribers", [&](Function* fn, uint8_t* parms) {
        for (const auto* p : fn->own_props) {
            if (!(p->prop_flags & CPF_Parm)) continue;
            if (p->pk == PropKind::Bool) bool_set(p, parms + p->offset, true);
            if (p->pk == PropKind::Int) std::memcpy(parms + p->offset, &nowhere, sizeof nowhere);
        }
    }, nullptr);
}
void UpdateObjectives(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const Name field = vm.get_name(f);
    vm.finish(f);
    update_objectives(*vm.world, self, names().str(field));
}
// 01291cd0
void SubObjectives(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name field = vm.get_name(f);
    alignas(8) uint8_t room[16] = {};
    auto* address = vm.get_ref(f, room);
    const bool reached = vm.get_bool(f);
    vm.finish(f);
    const auto* one = current_objective(self, names().str(field));
    if (one) {
        ScriptArray out;
        std::memcpy(&out, address, sizeof out);
        const auto steps = apt::property(one, "SubObjectives");
        const auto* step = prop_inner(steps.property);
        const int32_t stride = prop_element_stride(step), count = steps.array().num;
        int32_t taken = count;
        if (reached) {
            taken = std::max(0, std::min(count, get_int(one, "CurrentActiveSubObjectiveIndex") + 1));  // added to the list
        } else {
            for (int32_t i = 0; i < out.num; ++i) prop_destroy_elem(step, static_cast<uint8_t*>(out.data) + i * stride);
            array_free(out);
            out = {};
        }
        const int32_t had = out.num;
        array_resize(out, had + taken, stride);
        if (taken > 0) std::memset(static_cast<uint8_t*>(out.data) + had * stride, 0, size_t(taken) * size_t(stride));
        for (int32_t i = 0; i < taken; ++i)
            prop_copy_elem(step, static_cast<uint8_t*>(out.data) + (had + i) * stride, steps.element(i).data);
        std::memcpy(address, &out, sizeof out);
    }
    const uint32_t found = one != nullptr;
    if (r) std::memcpy(r, &found, sizeof found);
}
// 0128de20
void ActiveSubObjective(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name field = vm.get_name(f);
    alignas(8) uint8_t room[64] = {};
    auto* out = vm.get_ref(f, room);
    vm.finish(f);
    const auto* one = current_objective(self, names().str(field));
    const auto step = one ? apt::property(one, "SubObjectives").element(get_int(one, "CurrentActiveSubObjectiveIndex")) : apt::Value{};
    if (step.data) prop_copy_elem(step.property, out, step.data);
    const uint32_t found = step.data != nullptr;
    if (r) std::memcpy(r, &found, sizeof found);
}
// 012997b0
void SetActiveSubObjective(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const Name field = vm.get_name(f), step = vm.get_name(f);
    const bool only_higher = vm.get_bool(f);
    vm.finish(f);
    int32_t current = -1;
    if (const auto* list = rows_of(self, names().str(field)))
        for (size_t i = 0; i < list->size() && current < 0; ++i) {
            if (!apt::is_a(list->at(i), "UIDataProvider_TdGameObjectiveProvider")) continue;
            const auto steps = apt::property(list->at(i), "SubObjectives");
            for (int32_t j = 0; j < steps.array().num; ++j) {
                if (name_key(steps.element(j).field("SubObjectiveName").as<Name>(PropKind::Name)) != name_key(step)) continue;
                current = int32_t(i);
                set_int(list->at(i), "CurrentActiveSubObjectiveIndex", j);
                break;
            }
        }
    set_int(self, "CurrentObjectiveIndex", current);
    if (!only_higher || get_int(self, "LastReachedChallengeIndex") < current) set_int(self, "LastReachedChallengeIndex", current);
    update_objectives(*vm.world, self, names().str(field));
}

// The races: a row, the number of a race over both lists, and its map.
// 01298650
void StretchId(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t index = vm.get_int(f);
    const Name tag = vm.get_name(f);
    vm.finish(f);
    const auto* row = TimeTrials::row(self, tag, index);
    if (r) put_int(r, row ? TimeTrials::id_of(self, TimeTrials::name_of(row)) : -1);
}
// 01286340
void StretchIdOfName(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name name = vm.get_name(f);
    vm.finish(f);
    if (r) put_int(r, TimeTrials::id_of(self, name));
}
// 01298730
void StretchRow(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t id = vm.get_int(f);
    const Name tag = vm.get_name(f);
    vm.finish(f);
    int32_t found = -1;
    const auto wanted = apt::property(self, "StretchIdMapping").element(id);
    for (int32_t i = 0; wanted.data && found < 0; ++i) {
        const auto* row = TimeTrials::row(self, tag, i);
        if (!row) break;
        if (TimeTrials::name_of(row) == wanted.as<Name>(PropKind::Name)) found = i;
    }
    if (r) put_int(r, found);
}
// 01298570
void StretchMap(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const int32_t index = vm.get_int(f);
    const Name tag = vm.get_name(f);
    vm.finish(f);
    const auto* row = TimeTrials::row(self, tag, index);
    TEXT(row ? get_text(row, "MapFileName") : std::string());
}

#undef TEXT

}  // namespace

void add_resources(Runtime& rt) {
    provider_class("UIResourceDataProvider", std::make_unique<Resource>());
    provider_class("UIDataStore_GameResource", std::make_unique<Resources>());
    provider_class("UIDataStore_TdGameData", std::make_unique<GameData>());
    provider_class("UIDataProvider_TdTimeTrialStretch", std::make_unique<Stretch>(true));
    provider_class("UIDataProvider_TdLevelRaceStretch", std::make_unique<Stretch>(false));
    provider_class("UIDataStore_TdTimeTrialData", std::make_unique<TimeTrials>());
    provider_class("UIDataStore_TdStringList", std::make_unique<StringList>());
    provider_class("UIDataStore_TdUnlocksData", std::make_unique<Unlocks>());
    provider_class("UIDataStore_TdGameObjectivesData", std::make_unique<Objectives>());
    provider_class("UIDataStore_TdMiniMenuData", std::make_unique<MiniMenu>());
    static const struct { const char* name; NativeFn run; } natives[] = {
        {"UIDataStore_TdGameData.GetMapIndexFromFileName", MapIndexFromFile},
        {"UIDataStore_TdGameData.GetFileNameFromMapIndex", FileFromMap},
        {"UIDataStore_TdGameData.GetMapNameFromMapIndex", NameFromMap},
        {"UIDataStore_TdGameData.GetMapNumCheckpoints", MapCheckpoints},
        {"UIDataStore_TdGameData.GetCheckpointNameFromIndex", CheckpointName},
        {"UIDataStore_TdGameData.GetCheckpointNameFromIndexAndMap", CheckpointNameOfMap},
        {"UIDataStore_TdGameData.GetCheckpointImageMarkupFromIndex", CheckpointImage},
        {"UIDataStore_TdGameResource.GetProviderCount", ProviderCount},
        {"UIDataStore_TdGameResource.GetStringValueFromProviderSet", ProviderText},
        {"UIDataStore_TdGameResource.GetValueFromProviderSet", ProviderValue},
        {"UIDataStore_TdGameObjectivesData.GetNumFinishedObjectives", FinishedCount},
        {"UIDataStore_TdGameObjectivesData.UpdateObjectives", UpdateObjectives},
        {"UIDataStore_TdGameObjectivesData.GetSubObjectives", SubObjectives},
        {"UIDataStore_TdGameObjectivesData.GetActiveSubObjective", ActiveSubObjective},
        {"UIDataStore_TdGameObjectivesData.SetActiveSubObjective", SetActiveSubObjective},
        {"TdUIScene_ControlsSettings.GetKeyBindingsData", KeyBindingsData},
        {"UIDataStore_TdTimeTrialData.GetStretchId", StretchId},
        {"UIDataStore_TdTimeTrialData.GetStretchIdFromName", StretchIdOfName},
        {"UIDataStore_TdTimeTrialData.GetStretchProviderIndexFromId", StretchRow},
        {"UIDataStore_TdTimeTrialData.GetStretchMapFilename", StretchMap},
        {"UIDataStore_TdStringList.FindStr", FindText},
        {"UIDataStore_TdStringList.GetFieldIndex", FieldIndex}};
    for (const auto& native : natives) rt.vm.register_native(std::string("TdGame.") + native.name, native.run);
}

}  // namespace amr::ui
