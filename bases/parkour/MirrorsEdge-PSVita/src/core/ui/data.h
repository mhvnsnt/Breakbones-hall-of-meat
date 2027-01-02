// Inside of the data part: what a class of data provider does. Only data_*.cpp includes this.
// The number behind a function is the byte offset in the PC vtable of UIDataProvider, UIDataStore
// or of the two list interfaces (E: element provider, C: cell provider).
#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/ui/ui.h"
#include "core/vm.h"

namespace amr { struct MeProfile; }

namespace amr::ui {

struct Field {
    std::string name;
    FieldType type = FieldType::Property;
    std::vector<Object*> providers;
};

// Where a markup leads: a provider, the text of the field there, and the number behind a ';'.
struct Target {
    Object* provider = nullptr;
    std::string field;
    int32_t index = -1;
};

class Provider {
public:
    virtual ~Provider() = default;
    virtual void fields(Runtime&, Object* self, std::vector<Field>& out) const {}                              // 124
    virtual bool get(Runtime&, Object* self, const std::string& field, int32_t index, FieldValue& out) const;  // 11C
    virtual bool set(Runtime&, Object* self, const std::string& field, int32_t index, const FieldValue&) const {
        return false;                                                                                          // 120
    }
    virtual bool parse(Runtime&, Object* self, const std::string& markup, Target& out) const;                  // 13C
    virtual Object* default_provider(Runtime&, Object* self) const { return self; }                           // 134
    virtual bool writable(Runtime&, Object* self) const;  // WriteAccessType, byte 3C

    virtual void initialize(Runtime&, Object* self) const {}                       // 144, 148
    virtual void registered(Runtime&, Object* self, Object* player) const;         // 14C
    virtual void unregistered(Runtime&, Object* self, Object* player) const;       // 150

    // The lists. `self` is the object that resolve_list gave.
    virtual Object* resolve_list(Runtime&, Object* self, const std::string& field) const { return nullptr; }   // 154
    virtual void tags(Runtime&, Object* self, const std::string& field, std::vector<Name>& out) const {}       // C 08
    virtual bool rows(Runtime&, Object* self, const std::string& field, std::vector<int32_t>& out) const { return false; }  // E 10
    virtual int32_t count(Runtime& rt, Object* self, const std::string& field) const {                         // E 0C
        std::vector<int32_t> all;
        rows(rt, self, field, all);
        return int32_t(all.size());
    }
    virtual bool enabled(Runtime&, Object* self, const std::string& field, int32_t row) const { return true; } // E 14
    virtual bool sorts(const std::string& field) const { return false; }
    virtual bool cell(Runtime&, Object* self, const std::string& field, int32_t row, Name tag, FieldValue& out) const {
        return false;                                                                                          // C 10
    }
};

// The table of a class: the entry of the nearest super class that has one.
const Provider& provider(const Object* self);
void provider_class(const char* path, std::unique_ptr<Provider> entry);

// The two cuts of a markup. Splits at the first ':', else at the first '.' (00cc0790).
bool cut_provider(std::string& markup, std::string& first);
// Takes ";12" off the end, gives 12, or -1 without one (00cc0950).
int32_t cut_index(std::string& field);

// Script properties of a data object.
uint8_t* slot(Object* object, const char* name, const Property** property = nullptr);
int32_t get_int(const Object* object, const char* name, int32_t fallback = 0);
void set_int(Object* object, const char* name, int32_t value);
std::string get_text(const Object* object, const char* name);
void set_text(Object* object, const char* name, const std::string& value);
// 0128ab50 for a pad of the PlayStation 3: the picture of the button that has this command.
std::string bound_text(Runtime& rt, Object* store, const Object* input, const std::string& command);
std::string key_text(Runtime& rt, Object* store, const std::string& key);  // the picture of this key of the pad
// The button of this console for the command that the game's pad has on this key.
std::string button_text(Runtime& rt, const std::string& key, const std::string& command, bool shoulders_swapped);
std::string pad_label(Runtime& rt, Object* label, const std::string& text);  // the page of the pad
void pad_page_shown(Runtime& rt, Object* scene);
bool same_text(const std::string& a, const std::string& b);  // letters of any case
Object* make(Runtime&, const char* type, Object* outer, const char* name = nullptr);

std::string race_time(float seconds);  // 012d9ae0

// The maps and the checkpoints that the store TdGameData knows. An empty text or 0 past the end.
std::string map_text(const Object* store, int32_t map, const char* name);
std::string checkpoint_text(const Object* store, int32_t index, const char* name);  // of CurrentMapForCheckpoints
int32_t checkpoint_count(const Object* store, int32_t map);

// The stores of a client, the script object Engine.DataStoreClient.
Object* find_store(const Object* client, const std::string& tag);
bool add_store(Runtime&, Object* client, Object* store, Object* player);
bool remove_store(Runtime&, Object* client, Object* store);
Object* create_store(Runtime&, Object* client, Class* type);
void start_stores(Runtime&, Object* client, Object* player);

// Runtime::start calls this once its interaction exists: the client, then the stores of the configuration.
bool start_data(Runtime&, Object* player, std::string* error);
void stop_data(Runtime&);
// Into the parameter of this native that is a UIProviderScriptFieldValue.
void give_value(Vm&, const char* native, uint8_t* out, Name tag, const FieldValue& value);
Runtime* data_runtime();  // the one between start_data and stop_data: script natives get none

// Every setting at the value a new player has (011b9780).
void profile_defaults(World& world, Object* profile);

// The settings of a profile, by the number of the PC. False when the profile has no such setting.
bool setting_number(const Object* profile, int32_t id, float& out);
bool setting_whole(const Object* profile, int32_t id, int32_t& out);  // a set of bits, which a float cannot hold
bool setting_choice(const Object* profile, int32_t id, int32_t& out);  // 01018350: one with named values
bool setting_default(const Object* profile, int32_t id, float& out);
bool setting_limits(const Object* profile, int32_t id, float& low, float& high);
bool set_setting_number(Object* profile, int32_t id, float value);
bool setting_text(const Object* profile, int32_t id, std::string& out);
bool set_setting_text(Object* profile, int32_t id, const std::string& value);
void copy_settings(const Object* from, Object* to);  // 011999f0
void append_settings_version(Object* profile);
// Settings of a part that this console does not have, a motor and a motion sensor, are off in this profile.
void settings_of_console(Object* profile);
// All of them as the content of settings.sav. put_settings keeps the value of what the content does not name.
std::vector<uint8_t> take_settings(const Object* profile);
bool put_settings(Object* profile, const std::vector<uint8_t>& content);

// The services behind Engine.GameEngine.GetOnlineSubsystem: start_data makes them before the stores.
bool start_online(Runtime&, std::string* error);
// Where the settings of the player live between two runs. Without it they last until the end.
// `profile` is the one of the game, what the menus change is in it at once.
void set_save(Runtime&, MeProfile* profile, const std::string& dir);
void forget_save(Runtime&);

void forget_skin();
const std::vector<std::pair<Object*, Object*>>& style_states(Runtime&, const Object* style);  // UIStyle.StateDataMap
// Runtime::style for a state that no widget has to be in. `state` may be a template.
bool style_in_state(Runtime&, const uint8_t* reference, const Object* state, StyleValue& out);

// Each file adds its classes.
void add_stores(Runtime&);
void add_resources(Runtime&);
void add_fields(Runtime&);
void add_profile(Runtime&);
void add_online(Runtime&);
void add_styles(Runtime&);

}  // namespace amr::ui
