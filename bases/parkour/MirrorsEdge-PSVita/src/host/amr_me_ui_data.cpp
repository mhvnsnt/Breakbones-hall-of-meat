// What the data layer of the interface answers on the player's own files, for the comparison with the PC.
//   amr_me_ui_data texts <game folder> <language>    every localised text: file, section, key, text
//   amr_me_ui_data styles <packages> <game folder> <language>    the value of every style, for each state
//   amr_me_ui_data menus <packages> <game folder> <language>    every value that a widget of the scenes is bound to
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <fstream>
#include <sstream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/me_save.h"
#include "core/me_world.h"
#include "core/ui/data.h"
#include "core/vm.h"
#include "core/world.h"

using namespace amr;

namespace {

std::string quoted(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        if (uint8_t(c) < 32) {
            char code[8];
            std::snprintf(code, sizeof code, "\\u%04x", c);
            out += code;
        } else {
            out += c;
        }
    }
    return out + '"';
}
// A text that can be written to is a better match for std::quoted, which a header of the library can bring in.
std::string quoted(std::string& text) { return quoted(static_cast<const std::string&>(text)); }

int texts(const std::string& game, const std::string& language) {
    ConfigDb db;
    std::string error;
    if (!load_pc_config(game, language, &db, &error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    for (const auto& file : db.files) {
        if (file.name.size() > 4 && NameTable::lower(file.name.substr(file.name.size() - 4)) == ".ini") continue;
        for (const auto& section : file.sections) {
            std::set<std::string> seen;
            for (const auto& key : section.keys)
                if (seen.insert(NameTable::lower(key.key)).second)
                    std::printf("[%s,%s,%s,%s]\n", quoted(file.stem).c_str(), quoted(section.name).c_str(),
                                quoted(key.key).c_str(),
                                quoted(localize(db, section.name, key.key, file.stem)).c_str());
        }
    }
    return 0;
}

const char* const kPackages[] = {"Core", "Engine", "GameFramework", "IpDrv", "Ts", "Tp", "Fp", "TdGame",
                                 "UI_Fonts_Final", "DefaultUISkin", "UI_Skins", "TdUIResources", "TdUI", "TdUI_FrontEnd",
                                 "TdUI_InGame", "TdUI_InGame_Tutorial", "TdUI_Options"};

// The markups of every UIDataStoreBinding inside a value.
void bindings(const Property* p, const uint8_t* data, const std::function<void(const std::string&)>& found) {
    if (p->pk == PropKind::Struct) {
        const auto* type = prop_struct_type(p);
        if (!type) return;
        const bool one = names().str(type->name) == "UIDataStoreBinding";
        for (const auto* member : type->all_props) {
            if (one && names().str(member->name) == "MarkupString") {
                const auto text = str_get(*reinterpret_cast<const ScriptArray*>(data + member->offset));
                if (!text.empty()) found(text);
            } else if (!one) {
                bindings(member, data + member->offset, found);
            }
        }
    } else if (p->pk == PropKind::Array && prop_inner(p) && prop_inner(p)->pk == PropKind::Struct) {
        const auto list = *reinterpret_cast<const ScriptArray*>(data);
        for (int32_t i = 0; i < list.num; ++i)
            bindings(prop_inner(p), static_cast<const uint8_t*>(list.data) + size_t(i) * prop_element_stride(prop_inner(p)), found);
    }
}
// Values as JSON. An object is a number, floats are their bits.
struct Raw {
    std::map<const Object*, int> ids{{nullptr, 0}};
    std::vector<const Object*> order;
    int id(const Object* o) {
        const auto [it, fresh] = ids.emplace(o, int(ids.size()));
        if (fresh) order.push_back(o);
        return it->second;
    }
    std::string fields(const std::vector<Property*>& list, const uint8_t* at) {
        std::string out;
        for (const auto* p : list) out += (out.empty() ? "" : ",") + quoted(names().str(p->name)) + ":" + value(p, at + p->offset);
        return "{" + out + "}";
    }
    std::string value(const Property* p, const uint8_t* at) {
        std::string out;
        const int count = std::max(1, int(p->array_dim));
        for (int i = 0; i < count; ++i, at += p->elem_size) {
            std::string one = "null";
            uint32_t bits = 0;
            switch (p->pk) {
            case PropKind::Float: case PropKind::Int: std::memcpy(&bits, at, 4); one = std::to_string(bits); break;
            case PropKind::Byte: one = std::to_string(*at); break;
            case PropKind::Bool: one = bool_get(p, at) ? "1" : "0"; break;
            case PropKind::Name: { Name n; std::memcpy(&n, at, sizeof n); one = quoted(names().str(n)); break; }
            case PropKind::Str: one = quoted(str_get(*reinterpret_cast<const ScriptArray*>(at))); break;
            case PropKind::Object: case PropKind::Component: case PropKind::Class: {
                Object* o; std::memcpy(&o, at, sizeof o); one = std::to_string(id(o)); break; }
            case PropKind::Struct: one = fields(prop_struct_type(p)->all_props, at); break;
            case PropKind::Array: {
                one = "[";
                const auto a = apt::Value{p, at}.array();
                for (int32_t k = 0; k < a.num; ++k) { const auto e = apt::Value{p, at}.element(k); one += (k ? "," : "") + value(e.property, e.data); }
                one += "]";
                break;
            }
            default: break;
            }
            out += (i ? "," : "") + one;
        }
        return count > 1 ? "[" + out + "]" : out;
    }
};


// The styles as the packages hold them, before anything is resolved, for the program of the PC.
void raw_styles(ui::Runtime& rt) {
    Raw raw;
    auto id = [&](const Object* o) { return raw.id(o); };
    auto& order = raw.order;
    for (const Object* o : rt.world.linker().objects())
        if (o && o->cls && o->props && (apt::is_a(o, "UISkin") || apt::is_a(o, "UIStyle") || apt::is_a(o, "UIStyle_Data") || apt::is_a(o, "UIState"))) id(o);
    for (size_t i = 0; i < order.size(); ++i) {
        const Object* o = order[i];
        const auto* type = o->kind == ObjKind::Class ? static_cast<const Class*>(o) : nullptr;
        std::printf("{\"id\":%d,\"path\":%s,\"class\":%d,\"outer\":%d,\"archetype\":%d,\"flags\":%llu,\"super\":%d", id(o),
                    quoted(o->path()).c_str(), id(o->cls), id(o->outer), id(o->archetype), (unsigned long long)(o->flags),
                    type ? id(type->super) : 0);
        if (!type && o->props && o->cls && (apt::is_a(o, "UISkin") || apt::is_a(o, "UIStyle") || apt::is_a(o, "UIStyle_Data"))) {
            std::printf(",\"values\":%s", raw.fields(o->cls->all_props, o->props).c_str());
        }
        if (apt::is_a(o, "UIStyle")) {
            std::string all;
            for (const auto& [state, data] : ui::style_states(rt, o)) all += (all.empty() ? "[" : ",[") + std::to_string(id(state)) + "," + std::to_string(id(data)) + "]";
            std::printf(",\"states\":[%s]", all.c_str());
        }
        std::printf("}\n");
    }
}

// Calls the natives of a profile as the lines of a file say, "function<tab>argument<tab>...", one argument for each
// parameter: numbers and floats by their bits, lists of floats with commas. For the comparison with the PC.
// STORE= plays them on a data store, and "rows<tab>field" and "levels<tab>mask" are two more lines then.
// SCREEN=1: what the natives behind the applied profile leave, for a comparison with the functions of the PC.
int play_screen(ui::Runtime& rt, Object* controller) {
    auto call = [&](const char* name, float number, bool yes) {
        int answer = -1;
        const bool ran = rt.world.event_parms(controller, name, [&](Function* fn, uint8_t* parms) {
            if (fn->own_props.empty()) return;
            const auto* p = fn->own_props[0];
            const uint32_t bit = yes;
            if (p->pk == PropKind::Float) std::memcpy(parms + p->offset, &number, sizeof number);
            else std::memcpy(parms + p->offset, &bit, sizeof bit);
        }, [&](Function* fn, const uint8_t* parms) {
            if (!fn->own_props.empty()) answer = parms[fn->own_props[0]->offset] & 1;
        });
        if (!ran) std::fprintf(stderr, "%s did not run\n", name);
        return answer;
    };
    auto& state = *rt.vm.me_state;
    for (int i = -20; i <= 120; ++i) {
        const float value = float(i) / 10.f;
        call("SetGamma", value, false);
        call("SetContrast", value, false);
        uint32_t bits[3];
        std::memcpy(bits, &value, 4);
        std::memcpy(bits + 1, &state.display_gamma, 4);
        std::memcpy(bits + 2, &state.display_contrast, 4);
        std::printf("screen\t%u\t%u\t%u\n", bits[0], bits[1], bits[2]);
    }
    auto* engine = rt.world.game_engine();
    for (int i = 0; i < 16; ++i) {
        rt.world.set_bool(engine, "bSubtitlesEnabled", i & 1);
        rt.world.set_bool(engine, "bSubtitlesForcedOff", i & 2);
        auto* player = rt.world.get_object(controller, "Player");
        if (!(i & 8)) rt.world.set_object(controller, "Player", nullptr);
        call("SetShowSubtitles", 0.f, i & 4);
        rt.world.set_object(controller, "Player", player);
        std::printf("subtitles\t%d\t%d\t%d\n", i, rt.world.get_bool(engine, "bSubtitlesEnabled"),
                    call("IsShowingSubtitles", 0.f, false));
    }
    return 0;
}

// BINDS=file: the scripts of the game apply each controller type of the options, and the pad and the names of the
// buttons follow. Then bindings from the file, one set a line (key=command, tabs), for a comparison with the PC.
int play_bindings(ui::Runtime& rt, Object* controller, const char* path) {
    MeParkourInput pad;
    rt.vm.me_state->input = &pad;
    auto* input = ui::make(rt, "TdGame.TdPlayerInput", controller);
    rt.world.set_object(controller, "PlayerInput", input);
    auto* store = ui::find_store(rt.stores, "StringAliasBindings");
    auto* players = ui::find_store(rt.stores, "OnlinePlayerData");
    auto* shown = players ? rt.world.get_object(players, "ProfileProvider") : nullptr;
    std::ifstream lines(path);
    if (!store || !shown || !lines) return std::fprintf(stderr, "no store, no profile or no file\n"), 1;
    std::vector<std::string> commands;
    const auto map = apt::property(store, "MenuInputMapArray");
    for (int32_t i = 0; i < map.array().num; ++i)
        commands.push_back(names().str(map.element(i).field("FieldName").as<Name>(PropKind::Name)));
    for (int type = 0; type < 4; ++type) {
        ui::set_setting_number(rt.world.get_object(shown, "Profile"), 401, float(type));
        const bool ran = rt.world.event(controller, "SetControlBindingsProfileSettings");
        std::printf("type\t%c\t%d\t%d", 'A' + type, ran, pad.sticks_swapped());
        for (uint32_t bit = 0; bit < 10; ++bit) std::printf("\t%u", pad.actions(1u << bit));
        std::printf("\n");
        for (const auto& command : commands) {
            ui::FieldValue value;
            rt.read("<StringAliasBindings:" + command + ">", nullptr, value);
            std::printf("text\t%c\t%s\t%s\n", 'A' + type, command.c_str(), quoted(value.text).c_str());
        }
    }
    const Property* prop = nullptr;
    auto& list = *reinterpret_cast<ScriptArray*>(ui::slot(input, "Bindings", &prop));
    const auto bound = apt::property(input, "Bindings");
    for (std::string line; std::getline(lines, line);) {
        std::vector<std::pair<std::string, std::string>> set;
        for (size_t at = 0, end; at < line.size(); at = end + 1) {
            end = std::min(line.find('\t', at), line.size());
            const size_t equal = line.find('=', at);
            set.emplace_back(line.substr(at, equal - at), line.substr(equal + 1, end - equal - 1));
        }
        if (int32_t(set.size()) > list.num) return std::fprintf(stderr, "a set larger than the game's\n"), 1;
        for (int32_t i = 0; i < list.num; ++i) {
            const auto entry = bound.element(i);
            const bool used = i < int32_t(set.size());
            const Name key = used ? names().make_split(set[i].first) : Name();
            std::memcpy(const_cast<uint8_t*>(entry.field("Name").data), &key, sizeof key);
            str_set(*reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(entry.field("Command").data)), used ? set[i].second : "");
        }
        std::printf("set");
        for (const auto& command : commands)
            std::printf("\t%s", quoted(ui::bound_text(rt, store, input, command)).c_str());
        std::printf("\n");
    }
    rt.vm.me_state->input = nullptr;
    return 0;
}

int play_profile(ui::Runtime& rt, const char* path) {
    const char* tag = std::getenv("STORE");
    auto* type = rt.world.linker().find_class("TdGame.TdProfileSettings");
    auto* profile = tag ? ui::find_store(rt.stores, tag) : type ? rt.vm.new_object(type, nullptr, type->name) : nullptr;
    if (profile) type = profile->cls;
    std::ifstream lines(path);
    if (!profile || !lines) return std::fprintf(stderr, "%s: no profile or no file\n", path), 1;
    Raw raw;
    auto lists = [&] {  // each list of the store with the properties of its rows
        std::vector<ui::Field> fields;
        if (tag) ui::provider(profile).fields(rt, profile, fields);
        std::string out;
        for (const auto& field : fields) {
            if (field.providers.empty()) continue;
            out += (out.empty() ? "" : ",") + quoted(field.name) + ":[";
            for (size_t i = 0; i < field.providers.size(); ++i) {
                std::vector<Property*> own;
                for (auto* c = field.providers[i]->cls; c && names().str(c->name) != "UIResourceDataProvider"; c = c->super_class())
                    own.insert(own.end(), c->own_props.begin(), c->own_props.end());
                out += (i ? "," : "") + raw.fields(own, field.providers[i]->props);
            }
            out += "]";
        }
        return "{" + out + "}";
    };
    if (tag) std::printf("%s\n", lists().c_str());
    std::printf("%s\n", raw.fields(type->all_props, profile->props).c_str());
    for (std::string line; std::getline(lines, line);) {
        std::vector<std::string> words;
        for (size_t at = 0, end; at <= line.size(); at = end + 1) {
            end = std::min(line.find('\t', at), line.size());
            words.push_back(line.substr(at, end - at));
        }
        if (words[0] == "map" && words.size() == 6) {  // a setting gets another kind of mapping: the game has two of four
            const auto map = apt::property(profile, "ProfileMappings").element(std::atoi(words[1].c_str()));
            *const_cast<uint8_t*>(map.field("MappingType").data) = uint8_t(std::atoi(words[2].c_str()));
            size_t next = 3;
            for (const char* name : {"MinVal", "MaxVal", "RangeIncrement"}) {
                const uint32_t bits = uint32_t(std::strtoul(words[next++].c_str(), nullptr, 10));
                std::memcpy(const_cast<uint8_t*>(map.field(name).data), &bits, 4);
            }
        }
        if (words[0] == "rows" && words.size() == 2) {
            std::vector<int32_t> rows;
            const bool good = ui::provider(profile).rows(rt, profile, words[1], rows);
            std::string list;
            for (const int32_t row : rows) list += (list.empty() ? "" : ",") + std::to_string(row);
            std::printf("{\"ran\":%d,\"rows\":[%s]}\n", good, list.c_str());
            continue;
        }
        if (words[0] == "cells" && words.size() > 2) {  // every row that the list shows, with these columns
            std::vector<int32_t> rows;
            ui::provider(profile).rows(rt, profile, words[1], rows);
            std::string list;
            for (const int32_t row : rows)
                for (size_t i = 2; i < words.size(); ++i) {
                    ui::FieldValue cell;
                    const bool good = ui::provider(profile).cell(rt, profile, words[1], row, names().make_split(words[i]), cell);
                    list += (list.empty() ? "" : ",") + (good ? quoted(cell.text) : std::string("null"));
                }
            std::printf("{\"cells\":[%s]}\n", list.c_str());
            continue;
        }
        if ((words[0] == "get" && words.size() == 2) || (words[0] == "set" && words.size() == 3)) {
            ui::FieldValue value;
            if (words[0] == "set") value.text = words[2];
            const bool good = words[0] == "get" ? ui::provider(profile).get(rt, profile, words[1], -1, value)
                                                : ui::provider(profile).set(rt, profile, words[1], 0, value);
            std::printf("{\"ran\":%d,\"text\":%s}\n", good, quoted(good ? value.text : "").c_str());
            continue;
        }
        if (words[0] == "levels" && words.size() == 2) {
            auto* store = ui::find_store(rt.stores, "OnlinePlayerData");
            auto* shown = store ? rt.world.get_object(store, "ProfileProvider") : nullptr;
            if (shown) ui::set_setting_number(rt.world.get_object(shown, "Profile"), 1001, float(std::atoi(words[1].c_str())));
            std::printf("{\"ran\":%d}\n", shown != nullptr);
            continue;
        }
        std::string answer = "null";
        const bool ran = rt.world.event_parms(profile, words[0].c_str(), [&](Function* fn, uint8_t* parms) {
            size_t next = 1;
            for (const auto* p : fn->own_props) {
                if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm) || next >= words.size()) continue;
                const std::string& word = words[next++];
                auto* at = parms + p->offset;
                if (p->pk == PropKind::Str) str_set(*reinterpret_cast<ScriptArray*>(at), word);
                else if (p->pk == PropKind::Name) { const Name name = names().make_split(word); std::memcpy(at, &name, sizeof name); }
                else if (p->pk == PropKind::Byte) *at = uint8_t(std::strtoul(word.c_str(), nullptr, 10));
                else if (p->pk == PropKind::Array) {
                    auto* list = reinterpret_cast<ScriptArray*>(at);
                    std::stringstream parts(prop_inner(p)->pk == PropKind::Float ? word : std::string());
                    for (std::string part; std::getline(parts, part, ',');) {
                        array_resize(*list, list->num + 1, 4);
                        const uint32_t bits = uint32_t(std::strtoul(part.c_str(), nullptr, 10));
                        std::memcpy(static_cast<uint8_t*>(list->data) + (list->num - 1) * 4, &bits, 4);
                    }
                } else { const uint32_t bits = uint32_t(std::strtoul(word.c_str(), nullptr, 10)); std::memcpy(at, &bits, 4); }
            }
        }, [&](Function* fn, const uint8_t* parms) { answer = raw.fields(fn->own_props, parms); });
        if (tag) {
            std::printf("{\"ran\":%d,\"parms\":%s,\"current\":%d,\"last\":%d,\"lists\":%s}\n", ran, answer.c_str(),
                        ui::get_int(profile, "CurrentObjectiveIndex"), ui::get_int(profile, "LastReachedChallengeIndex"), lists().c_str());
            continue;
        }
        std::string bytes;
        char two[3];
        for (const uint8_t byte : ui::take_settings(profile)) std::snprintf(two, sizeof two, "%02x", byte), bytes += two;
        std::printf("{\"ran\":%d,\"parms\":%s,\"settings\":\"%s\"}\n", ran, answer.c_str(), bytes.c_str());
    }
    std::printf("%s\n", raw.fields(type->all_props, profile->props).c_str());
    return 0;
}

// Every style that a widget of the scenes names, for each state that the tables of the styles know.
void styles(ui::Runtime& rt) {
    auto numbers = [](const float* v, int n) {
        std::string out;
        char text[32];
        for (int i = 0; i < n; ++i) std::snprintf(text, sizeof text, i ? ",%.9g" : "%.9g", double(v[i])), out += text;
        return "[" + out + "]";
    };
    std::vector<Object*> states;
    std::vector<std::pair<const Object*, std::string>> widgets;
    for (Object* o : rt.world.linker().objects()) {
        if (!o || !o->cls || !o->props) continue;
        if (o->name.index && (o->flags & RF_ClassDefaultObject) && apt::is_a(o, "UIState")) states.push_back(o);
        if (apt::is_a(o, "UIObject") && !(o->flags & RF_ClassDefaultObject)) widgets.emplace_back(o, "");
    }
    const auto* kind = rt.world.linker().find("Engine.UIRoot.UIStyleReference");
    std::function<void(const Property*, const uint8_t*, const std::string&, const Object*)> visit =
        [&](const Property* p, const uint8_t* at, const std::string& name, const Object* widget) {
            if (p->pk == PropKind::Struct) {
                const auto* type = prop_struct_type(p);
                if (type == kind) {
                    for (Object* state : states) {
                        ui::StyleValue v;
                        if (!ui::style_in_state(rt, at, state, v)) continue;
                        const float fit[4] = {float(v.image_adjust[0]), float(v.image_adjust[1]), float(v.image_align[0]), float(v.image_align[1])};
                        int32_t ref[4] = {};
                        const apt::Value r{p, at};
                        std::memcpy(ref, r.field("AssignedStyleID").data, sizeof ref);
                        const auto* required = r.field("RequiredStyleClass").object();
                        std::printf("{\"id\":[%d,%d,%d,%d],\"tag\":%s,\"required\":%s,\"template\":%s,", ref[0], ref[1], ref[2], ref[3],
                                    quoted(names().str(r.field("DefaultStyleTag").as<Name>(PropKind::Name))).c_str(),
                                    quoted(required ? required->path() : "").c_str(), quoted(state->path()).c_str());
                        std::printf("\"widget\":%s,\"style\":%s,\"state\":%s,\"text\":%s,\"image\":%s,\"font\":%s,\"picture\":%s,"
                                    "\"uv\":%s,\"attributes\":%u,\"align\":[%d,%d,%d,%d],\"scale\":%s,\"spacing\":%s,\"fit\":[%d,%.9g],"
                                    "\"padding\":[%s,%s],\"adjust\":%s}\n",
                                    quoted(widget->path()).c_str(), quoted(name).c_str(), quoted(state->cls->path()).c_str(),
                                    numbers(v.text_color, 4).c_str(), numbers(v.image_color, 4).c_str(),
                                    quoted(v.font ? v.font->path() : "").c_str(), quoted(v.image ? v.image->path() : "").c_str(),
                                    numbers(v.coordinates, 4).c_str(), v.attributes, v.align[0], v.align[1], v.clip, v.clip_align,
                                    numbers(v.text_scale, 2).c_str(), numbers(v.text_spacing, 2).c_str(), v.auto_scale,
                                    double(v.auto_scale_minimum), numbers(v.text_padding, 2).c_str(),
                                    numbers(v.image_padding, 2).c_str(), numbers(fit, 4).c_str());
                    }
                    return;
                }
                if (type) for (const auto* inner : type->all_props) visit(inner, at + inner->offset, name + "." + names().str(inner->name), widget);
            }
        };
    for (const auto& [widget, unused] : widgets) {
        for (const auto* p : widget->cls->all_props) {
            visit(p, widget->props + p->offset, names().str(p->name), widget);
            const apt::Value value{p, widget->props + p->offset};
            const auto* part = value.object();
            if (!part || !part->props || !part->cls || !apt::is_a(part, "UIComponent")) continue;
            for (const auto* q : part->cls->all_props) visit(q, part->props + q->offset, names().str(p->name) + "/" + names().str(q->name), widget);
        }
    }
}

// Gives each setting of the profile another value through the store, as a menu does, and saves with the script.
bool change_settings(ui::Runtime& runtime, const std::string& save) {
    auto* store = ui::find_store(runtime.stores, "OnlinePlayerData");
    auto* shown = store ? runtime.world.get_object(store, "ProfileProvider") : nullptr;
    if (!shown) return false;
    std::vector<ui::Field> fields;
    ui::provider(shown).fields(runtime, shown, fields);
    for (const auto& field : fields) {
        const std::string markup = "<OnlinePlayerData:ProfileData." + field.name + ">";
        ui::FieldValue value, after;
        if (!runtime.read(markup, nullptr, value)) continue;
        const std::string before = value.text;
        const float number = value.current;
        if (value.type == ui::FieldType::RangeProperty) {
            const float step = value.nudge > 0.f ? value.nudge : 1.f;
            value.current += value.current + step <= value.maximum ? step : -step;
        } else {
            std::vector<int32_t> rows;
            std::string name;
            auto* owner = runtime.store(markup, nullptr, &name);
            auto* list = owner ? ui::provider(owner).resolve_list(runtime, owner, name) : nullptr;
            if (list) ui::provider(list).rows(runtime, list, name, rows);
            std::vector<Name> tags;
            if (list) ui::provider(list).tags(runtime, list, name, tags);
            for (const int32_t row : rows) {
                ui::FieldValue cell;
                if (!tags.empty() && ui::provider(list).cell(runtime, list, name, row, tags[0], cell) && cell.text != before) {
                    value.text = cell.text;
                    value.rows = {row};
                    break;
                }
            }
            if (rows.empty() && !before.empty() && before.find_first_not_of("0123456789") == std::string::npos)
                value.text = field.name == "Level Unlocked Mask" ? "2047" : std::to_string(std::stol(before) + 1);
        }
        const bool wrote = runtime.write(markup, nullptr, value);
        runtime.read(markup, nullptr, after);
        std::fprintf(stderr, "change %s: %d, \"%s\" %g -> \"%s\" %g\n", field.name.c_str(), wrote, before.c_str(),
                     double(number), after.text.c_str(), double(after.current));
    }
    runtime.world.event_parms(store, "SaveProfileData", nullptr, nullptr);
    std::fprintf(stderr, "saved in %s: %d\n", save.c_str(), finish_me_profile_saves(kMeSaveLimitMs));
    return true;
}

int menus(const std::string& folder, const std::string& game, const std::string& language,
          const std::string& save, bool only_styles) {
    Linker linker;
    std::string error;
    for (const char* name : kPackages) {
        auto package = Package::load_file(folder + "/" + name + ".upk", &error);
        if (!package) return std::fprintf(stderr, "%s: %s\n", name, error.c_str()), 1;
        linker.add_package(std::move(package));
    }
    linker.link();
    ConfigDb config;
    InstanceStats instances;
    if (!load_pc_config(game, language, &config, &error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    if (!instantiate_all(linker, &instances, [&] { apply_config(linker, config, config); }))
        return std::fprintf(stderr, "instances: %d failures\n", int(instances.failures)), 1;
    std::map<std::string, std::string> all;  // markup -> a widget that names it
    for (const Object* object : linker.objects()) {
        if (!object || !object->cls || !object->props || !apt::is_a(object, "UIScreenObject")) continue;
        const std::string path = object->path();
        if (path.find("Default__") != std::string::npos) continue;
        for (const auto* p : object->cls->all_props)
            bindings(p, object->props + p->offset, [&](const std::string& text) { all.emplace(text, path); });
    }

    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    world.set_game_config(config);
    register_me_pc_startup_natives(vm);
    ui::Runtime runtime(world, vm);
    ui::add_data(runtime);
    // The places that the scripts walk through: the client of the scenes up to the engine, and its one player.
    MeNativeState state;
    vm.me_state = &state;
    vm.register_native("Engine.UIRoot.GetSceneClient", [](Vm& vm, Frame& f, Object*, uint8_t* result) {
        vm.finish(f);
        if (result) std::memcpy(result, &vm.me_state->scene_client, sizeof(Object*));
    });
    vm.register_native("Engine.UIInteraction.GetPlayerControllerId", [](Vm& vm, Frame& f, Object*, uint8_t* result) {
        vm.get_int(f);
        vm.finish(f);
        const int32_t pad = 0;
        if (result) std::memcpy(result, &pad, sizeof pad);
    });
    Object* engine = world.game_engine();
    Object* viewport = ui::make(runtime, "Engine.GameViewportClient", engine);
    runtime.interaction = ui::make(runtime, "Engine.UIInteraction", viewport);
    state.scene_client = ui::make(runtime, "TdGame.TdGameUISceneClient", runtime.interaction);
    Object* player = ui::make(runtime, "Engine.LocalPlayer", engine);
    Object* controller = ui::make(runtime, "TdGame.TdPlayerController", nullptr);
    world.set_object(player, "Actor", controller);
    world.set_object(controller, "Player", player);
    const Property* players = nullptr;
    auto* held = reinterpret_cast<ScriptArray*>(ui::slot(engine, "GamePlayers", &players));
    array_resize(*held, 1, sizeof player);
    std::memcpy(held->data, &player, sizeof player);
    MeProfile profile = default_me_profile();
    if (!save.empty() && !load_me_profile(save, profile, &error)) std::fprintf(stderr, "profile.sav: %s\n", error.c_str());
    ui::set_save(runtime, &profile, save);
    if (!ui::start_data(runtime, player, &error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    if (auto* store = ui::find_store(runtime.stores, "OnlinePlayerData")) world.set_object(controller, "OnlinePlayerData", store);
    for (const auto& line : vm.log()) std::fprintf(stderr, "%s\n", line.c_str());

    if (std::getenv("KEYS")) {  // what the page of the pad gets, on an empty list and on one with an object
        auto* type = linker.find_class("TdGame.TdUIScene_ControlsSettings");
        for (int had = 0; type && had < 2; ++had)
            world.event_parms(type->cdo, "GetKeyBindingsData", [&](Function* fn, uint8_t* parms) {
                auto& list = *reinterpret_cast<ScriptArray*>(parms + fn->own_props[0]->offset);
                array_resize(list, had, sizeof type);
                if (had) std::memcpy(list.data, &controller, sizeof controller);
            }, [&](Function* fn, const uint8_t* parms) {
                const auto& list = *reinterpret_cast<const ScriptArray*>(parms + fn->own_props[0]->offset);
                for (int32_t i = 0; i < list.num; ++i) {
                    auto* one = static_cast<Object**>(list.data)[i];
                    std::printf("%s%s", i ? "\t" : "", one == controller ? "-" : ui::get_text(one, "Command").c_str());
                }
                std::printf("\n");
            });
        return 0;
    }
    if (std::getenv("SCREEN")) return play_screen(runtime, controller);
    if (const char* sets = std::getenv("BINDS")) return play_bindings(runtime, controller, sets);
    if (const char* calls = std::getenv("CALLS")) return play_profile(runtime, calls);
    if (only_styles) {
        runtime.skin = linker.find("UI_Skins.UI_Skins_TDUISkins2");
        if (std::getenv("RAW")) raw_styles(runtime);
        else styles(runtime);
        return 0;
    }
    for (const char* tag : {"OnlinePlayerData", "TdGameData"}) {
        auto* store = ui::find_store(runtime.stores, tag);
        std::vector<ui::Field> fields;
        if (store) ui::provider(store).fields(runtime, store, fields);
        std::fprintf(stderr, "%s: %zu fields\n", tag, fields.size());
        for (const auto& field : fields)
            std::fprintf(stderr, "  %s %d, %zu providers\n", field.name.c_str(), int(field.type), field.providers.size());
    }
    if (auto* store = ui::find_store(runtime.stores, "OnlinePlayerData"))
        if (auto* shown = world.get_object(store, "ProfileProvider")) {
            std::vector<ui::Field> fields;
            ui::provider(shown).fields(runtime, shown, fields);
            for (const auto& field : fields) all.emplace("<OnlinePlayerData:ProfileData." + field.name + ">", "");
        }
    if (std::getenv("CHANGE") && !change_settings(runtime, save)) return 1;
    std::set<std::string> inner;
    for (const auto& [markup, widget] : all) {
        ui::FieldValue value;
        std::string field;
        const bool one = markup.front() == '<' && markup.find('>') == markup.size() - 1;
        auto* store = one ? runtime.store(markup, nullptr, &field) : nullptr;
        const bool good = store && runtime.read(markup, nullptr, value);
        std::printf("{\"markup\":%s,\"widget\":%s,\"store\":%d,\"read\":%d,\"type\":%d,\"text\":%s,"
                    "\"range\":[%g,%g,%g,%g,%d],\"list\":[", quoted(markup).c_str(), quoted(widget).c_str(), store != nullptr,
                    good, int(value.type), quoted(value.text).c_str(), double(value.current), double(value.minimum),
                    double(value.maximum), double(value.nudge), value.whole_numbers);
        std::vector<int32_t> rows;
        std::vector<Name> tags;
        Object* list = store ? ui::provider(store).resolve_list(runtime, store, field) : nullptr;
        if (list) {
            ui::provider(list).rows(runtime, list, field, rows);
            ui::provider(list).tags(runtime, list, field, tags);
        }
        for (size_t i = 0; i < rows.size(); ++i) {
            std::printf("%s{\"row\":%d", i ? "," : "", rows[i]);
            for (const Name tag : tags) {
                ui::FieldValue cell;
                if (ui::provider(list).cell(runtime, list, field, rows[i], tag, cell) && !cell.text.empty()) {
                    inner.insert(cell.text);
                    std::printf(",%s:%s", quoted(names().str(tag)).c_str(), quoted(cell.text).c_str());
                }
            }
            std::printf("}");
        }
        inner.insert(value.text);
        std::printf("]}\n");
    }
    // The names that a value or a cell holds in its turn: the words that the player reads.
    for (const std::string& text : inner)
        if (ui::FieldValue value; text.size() > 1 && text.front() == '<' && text.back() == '>') {
            const bool good = runtime.read(text, nullptr, value);
            std::printf("{\"inner\":%s,\"read\":%d,\"text\":%s}\n", quoted(text).c_str(), good, quoted(value.text).c_str());
        }
    for (const auto& [what, times] : world.event_errors())
        std::fprintf(stderr, "script error, %llu times: %s\n", static_cast<unsigned long long>(times), what.c_str());
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string command = argc > 1 ? argv[1] : "";
    if (command == "texts" && argc == 4) return texts(argv[2], argv[3]);
    if ((command == "menus" || command == "styles") && (argc == 5 || argc == 6))
        return menus(argv[2], argv[3], argv[4], argc == 6 ? argv[5] : "", command == "styles");
    std::fprintf(stderr, "usage: amr_me_ui_data texts <game folder> <language>\n"
                         "       amr_me_ui_data menus <packages> <game folder> <language> [save folder]\n");
    return 2;
}
