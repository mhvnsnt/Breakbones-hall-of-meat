#include <cstdio>
#include <cstring>
#include <iterator>
#include <memory>
#include <unordered_map>

#include "core/config.h"
#include "core/linker.h"
#include "core/ui/base.h"
#include "core/ui/data.h"
#include "core/ui/widget_objects.h"
#include "core/world.h"
#include "host/ui_widget_bench.h"

namespace amr {
namespace {

ScriptArray& array_at(const uint8_t* at) { return *reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(at)); }
std::string line_of(const ui::FieldValue& v) {
    std::string out = std::to_string(int(v.type)) + "\t'" + v.text + "\t";
    for (const int32_t row : v.rows) out += " " + std::to_string(row);
    for (const float part : {v.current, v.minimum, v.maximum, v.nudge}) {
        uint32_t n;
        std::memcpy(&n, &part, sizeof n);
        out += "\t" + std::to_string(n);
    }
    return out + "\t" + std::to_string(int(v.whole_numbers));
}

bool same_words(const std::string& a, const std::string& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return std::tolower(uint8_t(x)) == std::tolower(uint8_t(y)); });
}

// A tree of providers for the bench, where each one says what it is asked.
struct Asked : ui::Provider {
    struct One {
        std::vector<ui::Field> fields;
        int number = 0;
    };
    mutable std::unordered_map<const Object*, One> all;
    void fields(ui::Runtime&, Object* self, std::vector<ui::Field>& out) const override { out = all[self].fields; }
    bool get(ui::Runtime&, Object* self, const std::string& field, int32_t index, ui::FieldValue&) const override { return tell("get", self, field, index); }
    bool set(ui::Runtime&, Object* self, const std::string& field, int32_t index, const ui::FieldValue&) const override { return tell("set", self, field, index); }
    bool tell(const char* what, Object* self, const std::string& field, int32_t index) const {
        std::printf("asked\t%s\t%d\t'%s\t%d\n", what, all[self].number, field.c_str(), index);
        return field.size() % 3 != 0;
    }
};

}  // namespace

// The stores of texts and of pictures, and what a markup changes for the rest of a text.
int ui_text_store_bench(Linker& linker, uint32_t seed, int count) {
    ConfigDb config;
    config.language = "INT";
    for (const char* package : {"Menu", "Other"}) {
        ConfigFile file;
        file.stem = package, file.name = file.stem + ".int";
        for (const char* section : {"Titles", "Go"}) {
            ConfigSection one;
            one.name = section;
            for (const char* key : {"Go", "Back", "None"}) {
                ConfigKey text;
                text.key = key;
                text.value = std::string(key) == "None" ? "<?nothing" : file.stem + ">" + section + ">" + key;
                std::printf("text\t%s\t%s\t%s\t%s\n", package, section, key, text.value.c_str());
                one.keys.push_back(text);
            }
            file.sections.push_back(one);
        }
        config.files.push_back(file);
    }
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    world.set_game_config(config);
    ui::Runtime runtime(world, vm);
    std::string error;
    if (!runtime.bind_layout(&error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    ui::add_data(runtime);
    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    const auto pick = [&](const auto& list) { return std::string(list[dice(uint32_t(std::size(list)))]); };
    const auto bits = [](float value) {
        uint32_t n;
        std::memcpy(&n, &value, sizeof n);
        return n;
    };
    auto* strings = vm.new_object(linker.find_class("Engine.UIDataStore_Strings"), nullptr, names().make("Texts"));
    auto* images = vm.new_object(linker.find_class("Engine.UIDataStore_Images"), nullptr, names().make("Pictures"));
    static const char* const kWords[] = {"Menu", "Other", "Titles", "Go", "Back", "None", "go", "TITLES", "", "menu"};
    static const char* const kPictures[] = {"EngineResources.DefaultTexture", "EngineResources.Black", "engineresources.black", "EngineResources.Nothing", "Engine.Texture2D", ""};
    static const char* const kPieces[] = {"XL=", "YL=", "xl=", "R=", "G=", "B=", "A=", "r=", "a=", "12", "-3.5", ".25", "1e1", " ", ";", ",", "x", "Z", "9"};
    for (const char* name : kPictures) {
        auto* there = linker.find(name);
        if (there && apt::is_a(there, "Surface")) std::printf("picture\t%s\n", name);
    }
    const auto pieces = [&](uint32_t most) {
        std::string out;
        for (uint32_t n = dice(most); n; --n) out += pick(kPieces);
        return out;
    };
    for (int n = 0; n < count; ++n) {
        if (n % 10 == 0) {  // the stores that a client makes from its list of classes
            static const char* const kClasses[] = {"Engine.UIDataStore_Strings", "Engine.UIDataStore_Images", "Engine.UIDataStore_Fonts", "Engine.UIDataStore",
                                                   "TdGame.UIDataStore_TdStringList", "Engine.UIDataStore_Nothing", "Engine.UIDataStore_StringAliasMap"};
            auto* client = vm.new_object(linker.find_class("Engine.DataStoreClient"), nullptr, names().make("Client"));
            auto& list = array_at(apt::property(client, "GlobalDataStoreClasses").data);
            array_resize(list, int32_t(dice(8)), sizeof(ScriptArray));
            std::printf("client");
            for (int32_t i = 0; i < list.num; ++i) {
                const std::string type = pick(kClasses);
                str_set(static_cast<ScriptArray*>(list.data)[i], type);
                auto* found = linker.find_class(type);
                auto* made = found ? vm.new_object(found, nullptr, names().make("Probe")) : nullptr;
                std::printf("\t%s|%s", type.c_str(), made ? names().str(apt::property(made, "Tag").as<Name>(PropKind::Name)).c_str() : "-");
            }
            std::printf("\n");
            ui::start_stores(runtime, client, nullptr);
            const auto stores = apt::property(client, "GlobalDataStores");
            std::printf("stores");
            for (int32_t i = 0; i < stores.array().num; ++i) std::printf("\t%s", stores.element(i).object()->cls->path().c_str());
            std::printf("\n");
        }
        // A store that makes its rows from the sections of a file, "<name> <class>".
        {
            std::vector<std::string> kTypes = {"TdGame.UIDataProvider_Nothing"}, kEnds = {"", " Nothing"};
            for (Object* one : linker.objects()) {
                auto* type = one && one->kind == ObjKind::Class ? static_cast<Class*>(one) : nullptr;
                bool row = false;
                for (auto* c = type; c; c = c->super_class()) row |= names().str(c->name) == "UIResourceDataProvider";
                if (!row || type->config_name.none() || kTypes.size() > 4) continue;
                const std::string name = names().str(type->name);
                std::string small = name;
                for (char& c : small) c = char(std::tolower(uint8_t(c)));
                kTypes.push_back(type->path());
                for (const std::string& end : {" " + name, " " + small, name, " " + name + " 2", " " + name}) kEnds.push_back(end);
            }
            static const char* const kNames[] = {"Edge", "Flight 2", "Go", "go_12", "Zed_0", "Alpha_7", "B", "", "None"};
            auto* store = vm.new_object(linker.find_class("Engine.UIDataStore_GameResource"), nullptr, names().make("Rows"));
            const auto types = apt::property(store, "ElementProviderTypes");
            array_resize(array_at(types.data), int32_t(dice(5)), prop_element_stride(prop_inner(types.property)));
            config.files.resize(2);
            std::printf("kinds");
            for (int32_t i = 0; i < types.array().num; ++i) {
                const auto one = types.element(i);
                const std::string type = pick(kTypes);
                const Name tag = names().make("Tag" + std::to_string(i));
                std::memcpy(const_cast<uint8_t*>(one.field("ProviderTag").data), &tag, sizeof tag);
                str_set(array_at(one.field("ProviderClassName").data), type);
                auto* found = linker.find_class(type);
                std::printf("\t%s|%d", type.c_str(), int(found != nullptr));
                if (!found) continue;
                const std::string stem = names().str(found->config_name);
                if (std::none_of(config.files.begin() + 2, config.files.end(), [&](const ConfigFile& f) { return f.stem == stem; })) {
                    ConfigFile file;
                    file.stem = stem, file.name = stem + ".ini";
                    config.files.push_back(file);
                }
            }
            std::printf("\n");
            std::vector<ConfigSection> sections;
            for (uint32_t k = dice(16); k; --k) {
                ConfigSection one;
                one.name = pick(kNames) + pick(kEnds);
                const auto same = [&](const ConfigSection& s) { return same_words(s.name, one.name); };
                if (one.name.empty() || std::any_of(sections.begin(), sections.end(), same)) continue;
                sections.push_back(one);
            }
            for (size_t f = 2; f < config.files.size(); ++f) config.files[f].sections = sections;
            std::printf("sections");
            for (const auto& one : sections) std::printf("\t%s", one.name.c_str());
            std::printf("\n");
            ui::provider(store).initialize(runtime, store);
            std::vector<ui::Field> lists;
            ui::provider(store).fields(runtime, store, lists);
            std::printf("made");
            for (const auto& list : lists) {
                std::printf("\t%s", list.name.c_str());
                for (const auto* row : list.providers) std::printf("|%s %s", names().str(row->cls->name).c_str(), names().str(row->name).c_str());
            }
            std::printf("\n");
        }
        for (int step = 0; step < 20; ++step) {
            std::string field = dice(3) ? "Menu.Titles." + pick(kWords) : pick(kWords);
            for (uint32_t more = dice(4); more; --more) field += "." + pick(kWords);
            ui::FieldValue value;
            const bool done = ui::provider(strings).get(runtime, strings, field, -1, value);
            std::printf("string\t'%s\t%d\t'%s\n", field.c_str(), int(done), value.text.c_str());
            field = pick(kPictures) + (dice(4) ? ";" : "") + pieces(7);
            value = {};
            const bool shown = ui::provider(images).get(runtime, images, field, -1, value);
            std::printf("image\t'%s\t%d\t%u\t%u\n", field.c_str(), int(shown), bits(value.current), bits(value.maximum));
        }
        // The lists of the options, TdStringList.
        auto* options = vm.new_object(linker.find_class("TdGame.UIDataStore_TdStringList"), nullptr, names().make("Options"));
        const auto data = apt::property(options, "StringData");
        auto& all = array_at(data.data);
        const int32_t lists = int32_t(dice(5));
        array_resize(all, lists, prop_element_stride(prop_inner(data.property)));
        std::printf("options\n");
        for (int32_t i = 0; i < lists; ++i) {
            const auto one = data.element(i);
            const Name tag = names().make(kWords[dice(4)]);
            std::memcpy(const_cast<uint8_t*>(one.field("Tag").data), &tag, sizeof tag);
            const std::string now = pick(kWords);
            str_set(array_at(one.field("CurrentValue").data), now);
            auto& held = array_at(one.field("Strings").data);
            array_resize(held, int32_t(dice(5)), sizeof(ScriptArray));
            std::printf("option\t%s\t'%s", names().str(tag).c_str(), now.c_str());
            for (int32_t k = 0; k < held.num; ++k) {
                const std::string text = pick(kWords);
                str_set(static_cast<ScriptArray*>(held.data)[k], text);
                std::printf("\t'%s", text.c_str());
            }
            std::printf("\n");
        }
        std::vector<ui::Field> fields;
        ui::provider(options).fields(runtime, options, fields);
        std::printf("listed");
        for (const auto& one : fields) std::printf("\t%s:%d", one.name.c_str(), int(one.type));
        std::printf("\n");
        for (int step = 0; step < 20; ++step) {
            const std::string field = kWords[dice(5)], text = pick(kWords);
            const bool write = dice(2);
            ui::FieldValue value;
            if (write) {
                value.text = text;
                for (uint32_t k = dice(3); k; --k) value.rows.push_back(int32_t(dice(6)) - 1);
                std::printf("choose\t%s\t'%s\t", field.c_str(), text.c_str());
                for (const int32_t row : value.rows) std::printf(" %d", row);
                std::printf("\t%d", int(ui::provider(options).set(runtime, options, field, -1, value)));
                for (int32_t i = 0; i < lists; ++i) std::printf("\t'%s", str_get(array_at(data.element(i).field("CurrentValue").data)).c_str());
                std::printf("\n");
                continue;
            }
            const bool done = ui::provider(options).get(runtime, options, field, -1, value);
            std::printf("chosen\t%s\t%d\t%d\t'%s\t", field.c_str(), int(done), int(value.type), value.text.c_str());
            for (const int32_t row : value.rows) std::printf(" %d", row);
            std::printf("\n");
            int32_t found = 0;
            world.event_parms(options, "FindStr", [&](Function* fn, uint8_t* parms) {
                const Name tag = names().make(field);
                std::memcpy(parms + fn->own_props[0]->offset, &tag, sizeof tag);
                str_set(array_at(parms + fn->own_props[1]->offset), text);
            }, [&](Function* fn, const uint8_t* parms) { std::memcpy(&found, parms + fn->return_prop->offset, sizeof found); });
            std::printf("find\t%s\t'%s\t%d\n", field.c_str(), text.c_str(), found);
        }
        // The pictures of the buttons by their meaning.
        for (const char* type : {"Engine.UIDataStore_StringAliasMap", "TdGame.UIDataStore_TdStringAliasMap"}) {
            static const char* const kSets[] = {"360", "PS3", "PC", "None", "None"};
            auto* aliases = vm.new_object(linker.find_class(type), nullptr, names().make("Aliases"));
            const auto map = apt::property(aliases, "MenuInputMapArray");
            array_resize(array_at(map.data), int32_t(dice(9)), prop_element_stride(prop_inner(map.property)));
            int32_t fake = 0;
            if (const auto platform = apt::property(aliases, "FakePlatform"); platform.data) {
                fake = 1 + int32_t(dice(2));
                std::memcpy(const_cast<uint8_t*>(platform.data), &fake, sizeof fake);
            }
            std::printf("aliases\t%d\n", fake);
            for (int32_t i = 0; i < map.array().num; ++i) {
                const auto one = map.element(i);
                const Name field = names().make(kWords[dice(6)]), set = names().make(kSets[dice(5)]);
                std::memcpy(const_cast<uint8_t*>(one.field("FieldName").data), &field, sizeof field);
                std::memcpy(const_cast<uint8_t*>(one.field("Set").data), &set, sizeof set);
                const std::string text = pieces(3);
                str_set(array_at(one.field("MappedText").data), text);
                std::printf("alias\t%s\t%s\t'%s\n", names().str(field).c_str(), names().str(set).c_str(), text.c_str());
            }
            fields.clear();
            ui::provider(aliases).fields(runtime, aliases, fields);
            std::printf("meant");
            for (const auto& one : fields) std::printf("\t%s:%d", one.name.c_str(), int(one.type));
            std::printf("\n");
            for (const char* word : kWords) {
                ui::FieldValue value;
                const bool done = ui::provider(aliases).get(runtime, aliases, word, -1, value);
                std::printf("meaning\t%s\t%d\t%d\t'%s\n", word, int(done), int(value.type), value.text.c_str());
            }
        }
        // Styles and fonts are numbers here: the look of style 3 has the colour 3 and the font 103.
        static uint8_t things[200];
        const auto style = [&](uint32_t number) {
            ui::StyleValue one;
            for (float& part : one.text_color) part = float(number);
            one.font = reinterpret_cast<Object*>(things + 100 + number);
            one.data = number ? reinterpret_cast<const Object*>(things + number) : nullptr;
            return one;
        };
        ui::TextLook look(style(0));
        std::printf("look\n");
        for (int step = 0; step < 40; ++step) {
            const uint32_t what = dice(9), number = 1 + dice(5);
            std::string field;
            int done = 1;
            if (what < 2) look.open_style(style(number));
            else if (what == 2) look.close_style();
            else if (what < 5) look.open_font(reinterpret_cast<Object*>(things + 110 + number));
            else if (what == 5) look.close_font();
            else if (what == 6) look.color(field = pieces(8));
            else {  // a number is a name here: 1 to 5 are there, 6 is a style without data for the state
                static const char* const kFields[] = {"/", "/", "1", "2", "3", "4", "5", "6", "7", "", "None"};
                field = pick(kFields);
                const uint32_t known = field.size() == 1 && field[0] >= '1' && field[0] <= '6' ? uint32_t(field[0] - '0') : 0;
                if (what == 7)
                    done = look.style_markup(field, [&](const std::string&, ui::StyleValue& out) {
                        out = style(known);
                        if (known == 6) out.data = nullptr;
                        return known != 0;
                    });
                else
                    done = look.font_markup(field, [&](const std::string&) { return known && known < 6 ? reinterpret_cast<Object*>(things + 110 + known) : nullptr; });
            }
            std::printf("change\t%u\t%u\t'%s", what, number, field.c_str());
            for (const float part : look.now.text_color) std::printf("\t%u", bits(part));
            std::printf("\t%d\t%d\n", int(reinterpret_cast<uint8_t*>(look.now.font) - things), done);
        }
    }
    return 0;
}

// The rows of the stores: each class of the game that is one, with random values in its properties.
int ui_row_bench(Linker& linker, const ConfigDb& config, uint32_t seed, int count) {
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    world.set_game_config(config);
    ui::Runtime runtime(world, vm);
    std::string error;
    if (!runtime.bind_layout(&error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    ui::add_data(runtime);
    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    const auto* top = linker.find_class("Engine.UIResourceDataProvider");
    Object* picture = linker.find("EngineResources.DefaultTexture");
    std::vector<Class*> types;
    for (Object* o : linker.objects())
        for (auto* c = o && o->kind == ObjKind::Class ? static_cast<Class*>(o) : nullptr; c; c = c->super_class())
            if (c == top) types.push_back(static_cast<Class*>(o));
    if (types.empty() || !picture) return std::fprintf(stderr, "no rows\n"), 1;
    static const char* const kTexts[] = {"", "edge", "a b", "Zed", "12"};
    ui::start_data(runtime, vm.new_object(linker.find_class("Engine.LocalPlayer"), nullptr, names().make("Owner")), &error);  // the natives of the scripts ask the runtime that has started
    auto* store = vm.new_object(linker.find_class("TdGame.UIDataStore_TdUnlocksData"), nullptr, names().make("Unlocks"));
    ui::provider(store).initialize(runtime, store);
    std::vector<ui::Field> held;
    ui::provider(store).fields(runtime, store, held);
    held.erase(std::remove_if(held.begin(), held.end(), [](const ui::Field& f) { return f.providers.empty(); }), held.end());
    // The races ask the store of the races and the profile of the player.
    auto* races = ui::find_store(runtime.stores, "TdTimeTrialData");
    auto* online = ui::find_store(runtime.stores, "OnlinePlayerData");
    auto* shown = online ? world.get_object(online, "ProfileProvider") : nullptr;
    auto* profile = vm.new_object(linker.find_class("TdGame.TdProfileSettings"), nullptr, names().make("Player"));
    if (!races || !shown || !profile) return std::fprintf(stderr, "no races %d %d %d %s\n", int(races != nullptr), int(online != nullptr), int(shown != nullptr), error.c_str()), 1;
    ui::profile_defaults(world, profile);
    const auto ids = apt::property(races, "StretchIdMapping"), bests = apt::property(races, "ProviderData").field("AllPersonalBestTimes");
    std::vector<ui::Field> tracks;
    ui::provider(races).fields(runtime, races, tracks);
    const auto prepare_races = [&] {
        world.set_object(shown, "Profile", dice(8) ? profile : nullptr);
        ui::set_setting_number(profile, 1150, float(dice(1u << 16)) * float(1u << dice(15)));
        int32_t open = 0;
        ui::setting_whole(profile, 1150, open);
        std::printf("races\t%d\t%d\t", int(world.get_object(shown, "Profile") != nullptr), open);
        array_resize(array_at(ids.data), 5, sizeof(Name));
        for (int i = 0; i < 5; ++i) {  // every name of a row is there, sometimes twice
            const Name one = names().make(i ? kTexts[i] : dice(2) ? "None" : kTexts[1 + dice(4)]);
            std::memcpy(static_cast<uint8_t*>(array_at(ids.data).data) + sizeof(Name) * size_t(i), &one, sizeof one);
            std::printf("%s%s", i ? "," : "", names().str(one).c_str());
        }
        array_resize(array_at(bests.data), int32_t(2 + dice(4)), sizeof(float));
        std::printf("\t");
        for (int32_t i = 0; i < bests.array().num; ++i) {
            const float time = float(int32_t(dice(4000)) - 1000) / 7.f;
            uint32_t raw;
            std::memcpy(static_cast<float*>(array_at(bests.data).data) + i, &time, 4), std::memcpy(&raw, &time, 4);
            std::printf("%s%u", i ? "," : "", raw);
        }
        std::printf("\n");
        for (const auto& list : tracks) {
            std::printf("track\t%s", list.name.c_str());
            for (auto* row : list.providers) {
                const auto name = apt::property(row, "StretchNameId"), map = apt::property(row, "MapFileName");
                if (!name.data || !map.data) return;
                const Name one = names().make(kTexts[1 + dice(4)]);
                std::memcpy(const_cast<uint8_t*>(name.data), &one, sizeof one);
                std::printf("\t%s|%s", names().str(one).c_str(), str_get(map.as<ScriptArray>(PropKind::Str)).c_str());
            }
            std::printf("\n");
            for (const char* ask : {"GetStretchId", "GetStretchProviderIndexFromId", "GetStretchMapFilename"}) {
                const int32_t index = int32_t(dice(uint32_t(list.providers.size()) + 4)) - 2;
                const Name tag = names().make(list.name);
                std::printf("track_%s\t%d\t", ask, index);
                world.event_parms(races, ask, [&](Function* fn, uint8_t* parms) {
                    for (const auto* p : fn->own_props)
                        if (p == fn->return_prop) continue;
                        else if (p->pk == PropKind::Name) std::memcpy(parms + p->offset, &tag, sizeof tag);
                        else if (p->pk == PropKind::Int) std::memcpy(parms + p->offset, &index, sizeof index);
                }, [&](Function* fn, const uint8_t* parms) {
                    const apt::Value answer{fn->return_prop, parms + fn->return_prop->offset};
                    if (fn->return_prop->pk == PropKind::Str) std::printf("'%s", str_get(answer.as<ScriptArray>(PropKind::Str)).c_str());
                    else std::printf("%d", answer.as<int32_t>(PropKind::Int));
                });
                std::printf("\n");
            }
        }
    };
    // The result of a run and the best times: a race of random numbers, and every name the pages ask.
    static const char* const kDatas[] = {"WorldsBest", "WorldsMonthlyBest", "WorldsWeeklyBest", "FriendsBest", "TargetTime", "CurrentTime", "OldPlayerBest"};
    static const char* const kBeaten[] = {"bBeatWorldRecord", "bBeatWorldMonthlyRecord", "bBeatWorldWeeklyRecord", "bBeatFriendsRecord", "bBeatPersonalRecord", "bBeatTargetTime"};
    static const char* const kBests[] = {"PlayerBest", "WorldsBest", "FriendsBest"};
    static const char* const kAsked[] = {"ResultString", "ResultTimeDesc", "TargetResult", "WorldsBestResult", "FriendsBestResult", "PlayerBestResult", "OldRecordResult",
                                         "CurrentResult", "NoResult", "PlayerBestTimeData", "WorldBestTimeData", "FriendBestTimeData", "NoTimeData", "CurrentTrack"};
    static const char* const kPart[] = {"PlayerName", "TotalTime", "TotalRating", "Other"};
    static const char* const kColumns[] = {"FormattedQualifyingTime", "FriendlyNameWLock", "StretchFlags", "FriendlyName"};
    for (const char* key : {"WorldWinText", "WorldMonthlyWinText", "WorldWeeklyWinText", "FriendWinText", "PersonalWinText", "TargetWinText", "WorldRecord", "FriendRecord", "OldRecord", "TargetRecord"})
        std::printf("text\tTdGameUI\tTdNewRecord\t%s\t%s\n", key, runtime.localize("TdNewRecord", key, "TdGameUI").c_str());
    std::printf("text\tTdGameUI\tTdTimeTrial\tUndefinedTime\t%s\n", runtime.localize("TdTimeTrial", "UndefinedTime", "TdGameUI").c_str());
    const auto fill_data = [&](const apt::Value& data) {  // name, bits of the time, rating
        const std::string who = kTexts[dice(5)];
        const float time = dice(5) ? float(dice(30000)) / 7.f : 3600.f;
        const int32_t rating = int32_t(dice(5));
        uint32_t raw;
        std::memcpy(&raw, &time, 4);
        str_set(array_at(data.field("PlayerName").data), who);
        std::memcpy(const_cast<uint8_t*>(data.field("TotalTime").data), &time, 4);
        std::memcpy(const_cast<uint8_t*>(data.field("TotalRating").data), &rating, 4);
        std::printf("\t'%s|%u|%d", who.c_str(), raw, rating);
    };
    const auto put_whole = [](Object* o, const char* name, int32_t value) { std::memcpy(const_cast<uint8_t*>(apt::property(o, name).data), &value, sizeof value); };
    const auto run_results = [&] {
        for (int which = 0; which < 2; ++which) {
            auto* result = dice(3) ? vm.new_object(linker.find_class("TdGame.TdTTResult"), nullptr, names().make("Result")) : nullptr;
            world.set_object(races, which ? "TTOnlineResult" : "TTOfflineResult", result);
            std::printf("result\t%s\t", which ? "TTOnlineResult" : "TTOfflineResult");
            for (const char* flag : kBeaten) {
                const bool on = !dice(5);
                if (result) bool_set(apt::property(result, flag).property, const_cast<uint8_t*>(apt::property(result, flag).data), on);
                std::printf("%d", int(result && on));
            }
            if (result)
                for (const char* name : kDatas) fill_data(apt::property(result, name));
            std::printf("\n");
        }
        for (const char* name : kBests) {
            const auto list = apt::property(races, "ProviderData").field(name);
            array_resize(array_at(list.data), int32_t(dice(4)), prop_element_stride(prop_inner(list.property)));
            std::printf("bests\t%s", name);
            for (int32_t i = 0; i < list.array().num; ++i) fill_data(list.element(i));
            std::printf("\n");
        }
        // The lists of the three have one size in the game; here none reads behind its end.
        int32_t least = 4;
        for (const char* name : kBests) least = std::min(least, apt::property(races, "ProviderData").field(name).array().num);
        const int32_t most = apt::property(races, "ProviderData").field("PlayerBest").array().num;
        const int32_t now = least && dice(3) ? int32_t(dice(uint32_t(least))) : most;
        const auto& list = tracks[dice(uint32_t(tracks.size()))];
        const int32_t track = int32_t(dice(uint32_t(list.providers.size()) + 2)) - 1;
        put_whole(races, "CurrentStretchId", now), put_whole(races, "CurrentStretchProviderIndex", track);
        std::printf("now\t%d\t%d\t%s\n", now, track, list.name.c_str());
        for (const char* first : kAsked)
            for (int i = 0; i < 4; ++i) {
                const bool column = !std::strcmp(first, "CurrentTrack");
                const std::string field = column ? std::string(first) + "." + list.name + "." + kColumns[i] : std::string(first) + "." + kPart[i];
                ui::FieldValue value;
                const bool done = ui::provider(races).get(runtime, races, field, -1, value);
                std::printf("special\t%s\t%d\t'%s\n", field.c_str(), int(done), value.text.c_str());
            }
    };
    // The fields that these stores have beside their lists, and the texts of the current objective.
    Object* stores[3] = {};
    const char* const kStores[] = {"TdGame.UIDataStore_TdGameData", "TdGame.UIDataStore_TdUnlocksData", "TdGame.UIDataStore_TdGameObjectivesData"};
    for (int i = 0; i < 3; ++i) {
        stores[i] = vm.new_object(linker.find_class(kStores[i]), nullptr, names().make("Store"));
        ui::provider(stores[i]).initialize(runtime, stores[i]);
        std::vector<ui::Field> all;
        ui::provider(stores[i]).fields(runtime, stores[i], all);
        std::printf("all_fields");
        for (const auto& one : all)
            if (one.type == ui::FieldType::ProviderCollection) std::printf("\t%s:%d:%d", one.name.c_str(), int(one.type), int(one.providers.size()));
        std::printf("\n");
        for (const char* name : {"TdMaps", "tdmaps", "Objectives", "TdArtworkUnlocks", "Nothing", ""}) {
            bool there = false;
            for (const auto& one : all) there |= one.type == ui::FieldType::ProviderCollection && ui::same_text(one.name, name);
            std::printf("resolve\t%s\t%d\t%d\n", name, int(there), int(ui::provider(stores[i]).resolve_list(runtime, stores[i], name) == stores[i]));
        }
        std::printf("own_fields\t%d", i);
        for (const auto& one : all)
            if (one.type != ui::FieldType::ProviderCollection) std::printf("\t%s:%d", one.name.c_str(), int(one.type));
        std::printf("\n");
    }
    std::vector<ui::Field> goals;
    ui::provider(stores[2]).fields(runtime, stores[2], goals);
    const auto ask_objectives = [&] {
        const int32_t current = int32_t(dice(4)) - 1;
        put_whole(stores[2], "CurrentObjectiveIndex", current);
        for (const auto& list : goals) {
            if (list.type != ui::FieldType::ProviderCollection || (list.name != "Objectives" && list.name != "Challenges")) continue;
            Object* one = current >= 0 && size_t(current) < list.providers.size() ? list.providers[size_t(current)] : nullptr;
            std::printf("goal\t%s", list.name.c_str());
            for (const char* name : {"FriendlyName", "Description", "ImagePath"}) {
                if (!one) break;
                const std::string text = !std::strcmp(name, "ImagePath") && dice(2) ? "EngineResources.DefaultTexture" : kTexts[dice(5)];
                str_set(array_at(apt::property(one, name).data), text);
                std::printf("\t'%s", text.c_str());
            }
            std::printf("\n");
        }
        for (const char* start : {"CurrentObjective", "CurrentChallenge", "currentobjective", "Other"})
            for (const char* end : {"FriendlyName", "Description", "Image", "Other", ""}) {
                const std::string field = std::string(start) + end;
                ui::FieldValue value;
                const bool done = ui::provider(stores[2]).get(runtime, stores[2], field, -1, value);
                std::printf("goal_ask\t%s\t%d\t%d\t'%s\n", field.c_str(), int(done), int(value.image != nullptr), value.text.c_str());
            }
    };
    // What a script gets in its UIProviderFieldValue.
    const auto told = [](Function* fn, const uint8_t* parms) {
        int32_t done = 0;
        std::memcpy(&done, parms + fn->return_prop->offset, sizeof done);
        for (const auto* p : fn->own_props)
            if (p->pk == PropKind::Struct) {
                const apt::Value value{p, parms + p->offset};
                std::printf("%d\t%s\t%d\t%d\t%d\t'%s\n", int(done != 0), names().str(value.field("PropertyTag").as<Name>(PropKind::Name)).c_str(),
                            int(*value.field("PropertyType").data), int(value.field("ImageValue").object() != nullptr),
                            value.field("ArrayValue").array().num, str_get(value.field("StringValue").as<ScriptArray>(PropKind::Str)).c_str());
            }
    };
    for (int n = 0; n < count; ++n) {
        // Each third time a row of the store of the bonus, for the question of the scripts to a store.
        const auto* list = n % 3 == 2 && !held.empty() ? &held[dice(uint32_t(held.size()))] : nullptr;
        const int32_t place = list ? int32_t(dice(uint32_t(list->providers.size()))) : 0;
        auto* o = list ? list->providers[size_t(place)] : vm.new_object(types[size_t(n) % types.size()], nullptr, names().make("Row"));
        if (!o) continue;
        auto* type = o->cls;
        const bool stretch = apt::property(o, "StretchNameId").data != nullptr;
        if (stretch) prepare_races(), run_results(), ask_objectives();
        std::printf("row\t%s\n", names().str(type->name).c_str());
        std::vector<std::string> tags;
        for (auto* c = type; c; c = c->super_class()) {
            for (const auto* p : c->own_props) {
                const std::string name = names().str(p->name);
                bool surface = false;
                std::string value = "-", list;
                auto* at = o->props + p->offset;
                if (p->pk == PropKind::Int) {
                    const int32_t number = int32_t(dice(2000)) - 1000;
                    std::memcpy(at, &number, 4), value = std::to_string(number);
                } else if (p->pk == PropKind::Float) {
                    const float number = float(int32_t(dice(4000)) - 2000) / 7.f;
                    uint32_t raw;
                    std::memcpy(at, &number, 4), std::memcpy(&raw, &number, 4), value = std::to_string(raw);
                } else if (p->pk == PropKind::Bool) {
                    const bool on = dice(2);
                    bool_set(p, at, on), value = std::to_string(int(on));
                } else if (p->pk == PropKind::Byte) {
                    *at = uint8_t(dice(9)), value = std::to_string(int(*at));
                    if (p->ref && p->ref->kind == ObjKind::Enum)
                        for (const auto one : static_cast<const Enum*>(p->ref)->values) list += (list.empty() ? "" : ",") + names().str(one);
                } else if (p->pk == PropKind::Str) {
                    value = name == "ImageMarkup" && dice(2) ? "EngineResources.DefaultTexture" : kTexts[dice(5)];
                    str_set(array_at(at), value);
                } else if (p->pk == PropKind::Name) {
                    value = stretch || dice(4) ? kTexts[1 + dice(4)] : "None";
                    const Name one = names().make(value);
                    std::memcpy(at, &one, sizeof one);
                } else if (p->pk == PropKind::Object) {
                    for (const auto* t = p->ref && p->ref->kind == ObjKind::Class ? static_cast<const Class*>(p->ref) : nullptr; t; t = t->super_class())
                        surface |= names().str(t->name) == "Surface";
                    Object* one = surface && dice(2) ? picture : nullptr;
                    std::memcpy(at, &one, sizeof one), value = one ? "1" : "0";
                }
                std::printf("property\t%s\t%d\t%s\t%d\t%s\t'%s\n", name.c_str(), int(p->pk), names().str(p->cls ? p->cls->name : Name{}).c_str(), int(surface), list.c_str(), value.c_str());
                tags.push_back(name);
            }
            if (c == top) break;
        }
        std::vector<ui::Field> fields;
        ui::provider(o).fields(runtime, o, fields);
        std::printf("fields");
        for (const auto& one : fields) std::printf("\t%s:%d", one.name.c_str(), int(one.type));
        std::printf("\n");
        tags.push_back("Nothing");
        if (stretch)
            for (const char* own : {"FormattedQualifyingTime", "FriendlyNameWLock", "Image"}) tags.push_back(own);
        for (const auto& tag : tags) {
            ui::FieldValue value;
            const bool done = ui::provider(o).get(runtime, o, tag, -1, value);
            std::printf("cell\t%s\t%d\t%d\t%d\t'%s\n", tag.c_str(), int(done), int(value.type), int(value.image != nullptr), value.text.c_str());
            std::printf("asked\t%s\t", tag.c_str());
            world.event_parms(o, "GetFieldValueFromScript", [&](Function* fn, uint8_t* parms) {
                str_set(array_at(parms + fn->own_props[0]->offset), tag);
                const int32_t none = -1;
                for (const auto* p : fn->own_props)
                    if (p->pk == PropKind::Int && p != fn->return_prop) std::memcpy(parms + p->offset, &none, sizeof none);
            }, told);
            if (!list) continue;
            const int32_t row = dice(4) ? place : place + int32_t(list->providers.size());
            std::printf("held\t%s\t%d\t", tag.c_str(), int(row == place));
            world.event_parms(store, "GetValueFromProviderSet", [&](Function* fn, uint8_t* parms) {
                const Name names_of[] = {names().make(list->name), names().make(tag)};
                int name = 0;
                for (const auto* p : fn->own_props)
                    if (p->pk == PropKind::Name && name < 2) std::memcpy(parms + p->offset, &names_of[name++], sizeof(Name));
                    else if (p->pk == PropKind::Int && p != fn->return_prop) std::memcpy(parms + p->offset, &row, sizeof row);
            }, told);
            std::printf("held_text\t%s\t%d\t", tag.c_str(), int(row == place));
            world.event_parms(store, "GetStringValueFromProviderSet", [&](Function* fn, uint8_t* parms) {
                const Name names_of[] = {names().make(list->name), names().make(tag)};
                int name = 0;
                for (const auto* p : fn->own_props)
                    if (p->pk == PropKind::Name && name < 2) std::memcpy(parms + p->offset, &names_of[name++], sizeof(Name));
                    else if (p->pk == PropKind::Int && p != fn->return_prop) std::memcpy(parms + p->offset, &row, sizeof row);
            }, [](Function* fn, const uint8_t* parms) {
                int32_t done = 0;
                std::memcpy(&done, parms + fn->return_prop->offset, sizeof done);
                for (const auto* p : fn->own_props)
                    if (p->pk == PropKind::Str) std::printf("%d\t'%s\n", int(done != 0), str_get(apt::Value{p, parms + p->offset}.as<ScriptArray>(PropKind::Str)).c_str());
            });
        }
    }
    return 0;
}

// The way of a field through a tree of providers, "Alpha;2.Beta:Gamma;1".
int ui_path_bench(Linker& linker, const ConfigDb& config, uint32_t seed, int count) {
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    world.set_game_config(config);
    ui::Runtime runtime(world, vm);
    std::string error;
    if (!runtime.bind_layout(&error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    ui::add_data(runtime);
    auto made = std::make_unique<Asked>();
    auto& asked = *made;
    ui::provider_class("UIDataProvider", std::move(made));
    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    static const char* const kNames[] = {"Alpha", "beta", "Gamma", "Alpha_2", "Alpha_02"};
    static const char* const kParts[] = {"Alpha", "ALPHA", "Beta", "Gamma", "Alpha_2", "Alpha_02", "", "Other"};
    static const char* const kTails[] = {"", "", "", "", ";0", ";1", ";2", ";-1", ";-2", ";", ";x", ";1x", "; 1", ";1;2"};
    for (int n = 0; n < count; ++n) {
        std::printf("round\n");
        std::vector<Object*> tree;
        for (int i = 0; i < 7; ++i) {
            auto* o = vm.new_object(linker.find_class("Engine.UIDataProvider"), nullptr, names().make("P" + std::to_string(i)));
            asked.all[o].number = i;
            tree.push_back(o);
        }
        for (int i = 6; i >= 0; --i) {
            const uint8_t access = uint8_t(dice(3));
            const Property* p = nullptr;
            auto* at = ui::slot(tree[size_t(i)], "WriteAccessType", &p);
            if (!at) return std::fprintf(stderr, "no access\n"), 1;
            *at = access;
            std::printf("provider\t%d\t%d", i, int(access));
            for (uint32_t k = dice(5); k; --k) {
                ui::Field field{kNames[dice(5)], dice(4) ? dice(2) ? ui::FieldType::Provider : ui::FieldType::ProviderCollection : ui::FieldType(dice(5)), {}};
                std::printf("\t%s,%d,", field.name.c_str(), int(field.type));
                for (uint32_t c = dice(4); c && i < 6; --c) {
                    const uint32_t to = uint32_t(i) + 1 + dice(uint32_t(6 - i));
                    field.providers.push_back(tree[to]);
                    std::printf(" %u", to);
                }
                asked.all[tree[size_t(i)]].fields.push_back(field);
            }
            std::printf("\n");
        }
        for (int step = 0; step < 60; ++step) {
            std::string path;
            for (uint32_t parts = 1 + dice(5); parts; --parts) {
                path += std::string(kParts[dice(dice(3) ? 6 : 8)]) + kTails[dice(sizeof kTails / sizeof *kTails)];
                if (parts > 1) path += dice(4) ? "." : ":";
            }
            const bool write = dice(2);
            std::printf("run\t%s\t'%s\n", write ? "set" : "get", path.c_str());
            ui::FieldValue value;
            const auto& ops = runtime.store_ops(tree[0]);
            const bool done = write ? ops.set(runtime, tree[0], path, value) : ops.get(runtime, tree[0], path, value);
            std::printf("answer\t%d\n", int(done));
        }
    }
    return 0;
}

int ui_field_bench(Linker& linker, const ConfigDb& config, uint32_t seed, int count) {
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    world.set_game_config(config);
    ui::Runtime runtime(world, vm);
    std::string error;
    if (!runtime.bind_layout(&error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    ui::add_data(runtime);
    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    static const char* const kNames[] = {"None", "Alpha", "Beta", "Gamma", "Delta"};
    static const char* const kTexts[] = {"", "edge", "EDGE", "a.b", "Zed", "12"};
    static const char* const kCalls[] = {"AddField", "AddField", "RemoveField", "FindFieldIndex", "ClearFields", "GetCollectionValueSchema",
                                         "GetCollectionValueArray", "GetCollectionValueArray", "SetCollectionValueArray", "InsertCollectionValue",
                                         "InsertCollectionValue", "InsertCollectionValue", "InsertCollectionValue", "RemoveCollectionValue",
                                         "RemoveCollectionValueByIndex", "ReplaceCollectionValue", "ReplaceCollectionValueByIndex",
                                         "ClearCollectionValueArray", "GetCollectionValue", "FindCollectionValueIndex", "get", "set", "set",
                                         "InitializeRuntimeFields"};
    for (int n = 0; n < count; ++n) {
        std::printf("round\n");
        auto* store = vm.new_object(linker.find_class("Engine.UIDataStore_Registry"), nullptr, names().make("Store"));
        ui::provider(store).initialize(runtime, store);
        auto* o = world.get_object(store, "RegistryDataProvider");
        auto* scene = vm.new_object(linker.find_class("Engine.SceneDataStore"), nullptr, names().make("Scene"));
        if (!o || !scene) return std::fprintf(stderr, "no provider\n"), 1;
        ui::provider(scene).initialize(runtime, scene);
        const auto* own = world.get_object(scene, "SceneDataProvider");
        std::printf("start\t%s\t%s\n", names().str(o->cls->name).c_str(), own ? names().str(own->cls->name).c_str() : "None");
        world.set_object(scene, "SceneDataProvider", o);
        for (int step = 0; step < 50; ++step) {
            const std::string call = kCalls[dice(sizeof kCalls / sizeof *kCalls)];
            if (call == "get" || call == "set") {
                const std::string field = kNames[1 + dice(4)];
                ui::FieldValue value;
                if (call == "set") {
                    value.type = ui::FieldType(dice(4)), value.text = kTexts[dice(6)];
                    for (uint32_t i = dice(4); i; --i) value.rows.push_back(int32_t(dice(9)));
                    value.current = float(dice(90)) / 8.f, value.minimum = float(dice(9)), value.maximum = float(dice(99)), value.nudge = .5f;
                    value.whole_numbers = dice(2);
                }
                // The provider itself, or one of the two stores that stand before it.
                Object* const doors[] = {o, store, scene};
                const uint32_t door = dice(3);
                auto* asked = doors[door];
                std::printf("run\t%s%s\t%s\t%s\n", call.c_str(), door == 0 ? "" : door == 1 ? " registry" : " scene", field.c_str(), line_of(value).c_str());
                const bool done = call == "get" ? ui::provider(asked).get(runtime, asked, field, -1, value) : ui::provider(asked).set(runtime, asked, field, -1, value);
                std::printf("answer\t%d\n", int(done));
                if (done && call == "get") std::printf("value\t%s\n", line_of(value).c_str());
                continue;
            }
            std::string line, out;
            const auto fill = [&](Function* fn, uint8_t* parms) {
                for (const auto* p : fn->own_props) {
                    if (!(p->prop_flags & CPF_Parm) || p == fn->return_prop) continue;
                    auto* at = parms + p->offset;
                    const std::string name = names().str(p->name);
                    if (p->pk == PropKind::Name) {
                        const uint32_t pick = dice(12);  // few fields and cells, so that the calls meet
                        const Name one = names().make(name == "FieldName" ? kNames[pick ? 1 + pick % 3 : 0] : kNames[pick % 4]);
                        std::memcpy(at, &one, sizeof one);
                        line += "\t" + names().str(one);
                    } else if (p->pk == PropKind::Bool) {
                        const bool on = dice(3) == 0;
                        bool_set(p, at, on);
                        line += "\t" + std::to_string(int(on));
                    } else if (p->pk == PropKind::Byte) {
                        *at = uint8_t(dice(4));
                        line += "\t" + std::to_string(int(*at));
                    } else if (p->pk == PropKind::Int) {
                        const int32_t number = call == "InsertCollectionValue" ? int32_t(dice(2)) - 1 : int32_t(dice(5)) - 1;
                        std::memcpy(at, &number, sizeof number);
                        line += "\t" + std::to_string(number);
                    } else if (p->pk == PropKind::Str) {
                        const std::string text = kTexts[dice(6)];
                        str_set(array_at(at), text);
                        line += "\t'" + text;
                    } else if (p->pk == PropKind::Array) {
                        const bool texts = prop_inner(p)->pk == PropKind::Str;
                        const uint32_t size = dice(4);
                        array_resize(array_at(at), int32_t(size), prop_element_stride(prop_inner(p)));
                        line += "\t";
                        for (uint32_t i = 0; i < size; ++i) {
                            const std::string text = texts ? kTexts[dice(6)] : kNames[1 + dice(4)];
                            if (texts) str_set(static_cast<ScriptArray*>(array_at(at).data)[i], text);
                            else static_cast<Name*>(array_at(at).data)[i] = names().make(text);
                            line += (i ? "|" : "") + text;
                        }
                        line += "/" + std::to_string(size);
                    }
                }
                std::printf("run\t%s%s\n", call.c_str(), line.c_str());
            };
            const auto read = [&](Function* fn, const uint8_t* parms) {
                if (const auto* p = fn->return_prop) {
                    int32_t value;
                    std::memcpy(&value, parms + p->offset, sizeof value);
                    std::printf("answer\t%d\n", p->pk == PropKind::Bool ? int(bool_get(p, parms + p->offset)) : value);
                }
                for (const auto* p : fn->own_props) {
                    if (!(p->prop_flags & CPF_OutParm) || p == fn->return_prop) continue;
                    const auto* at = parms + p->offset;
                    std::string text;
                    if (p->pk == PropKind::Int) text = std::to_string(*reinterpret_cast<const int32_t*>(at));
                    if (p->pk == PropKind::Str) text = str_get(array_at(at));
                    if (p->pk == PropKind::Array)
                        for (int32_t i = 0; i < array_at(at).num; ++i)
                            text += (i ? "|" : "") + (prop_inner(p)->pk == PropKind::Str ? str_get(static_cast<ScriptArray*>(array_at(at).data)[i])
                                                                                       : names().str(static_cast<Name*>(array_at(at).data)[i]));
                    std::printf("out\t'%s\n", text.c_str());
                }
            };
            if (!world.event_parms(o, call.c_str(), fill, read)) return std::fprintf(stderr, "%s: no such function\n", call.c_str()), 1;
            std::vector<ui::Field> fields;
            ui::provider(o).fields(runtime, o, fields);
            for (const auto& one : fields) out += "\t" + one.name + ":" + std::to_string(int(one.type));
            std::printf("fields%s\n", out.c_str());
        }
    }
    return 0;
}

}  // namespace amr
