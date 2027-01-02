// The block "data" of the runtime put together: the stores of a session, what a widget is bound to, and the
// natives of Engine.DataStoreClient.
#include <cstring>

#include "core/core_operators.h"
#include "core/ui/base.h"
#include "core/ui/data.h"
#include "core/world.h"

namespace amr::ui {

namespace {

// The name and the field of a text that is one markup and nothing else, "<TdGameData:TdMaps>".
bool one_markup(const std::string& text, std::string& tag, std::string& field) {
    if (text.size() < 3 || text.front() != '<' || text.back() != '>' || text.find('<', 1) != std::string::npos ||
        text.find('>') != text.size() - 1) return false;
    const auto inside = text.substr(1, text.size() - 2);
    const auto cut = inside.find(':');
    if (cut == std::string::npos) return false;
    tag = inside.substr(0, cut);
    field = inside.substr(cut + 1);
    return true;
}

// 00c8ec10 and 00c58c10: the script of the store keeps its list of subscribers.
void tell(Runtime& rt, Object* store, const char* event, Object* widget) {
    if (!store) return;
    rt.world.event_parms(store, event, [&](Function* fn, uint8_t* parms) {
        if (!fn->own_props.empty()) std::memcpy(parms + fn->own_props[0]->offset, &widget, sizeof widget);
    }, nullptr);
}

struct Binding {
    uint8_t* base = nullptr;
    const Struct* type = nullptr;
    template <class T> T* at(const char* name) const {
        const auto* p = apt::find_property(type, name);
        return p ? reinterpret_cast<T*>(base + p->offset) : nullptr;
    }
};
Binding binding(Object* widget, const char* name) {
    const Property* p = nullptr;
    auto* at = slot(widget, name, &p);
    return at && p->pk == PropKind::Struct ? Binding{at, prop_struct_type(p)} : Binding{};
}

// The options that change nothing on this console take the disabled state of the game, as the scene of the video
// options does on the PC with those that the machine cannot do (TdUIScene_VideoSettingsPC.DisableVideoSettings).
bool without_effect(const std::string& markup) {
    for (const char* name : {"OnlinePlayerData:ProfileData.ControllerVibration",
                             "OnlinePlayerData:ProfileData.ControllerTilt",
                             "OnlinePlayerData:ProfileData.MeasurementUnits",  // the races, which do not start here
                             "TdStringList:Antialiasing",
                             "TdStringList:AudioDevices", "TdStringList:GraphicsQuality", "TdStringList:PhysXSupport",
                             "TdStringList:ScreenResolution", "TdStringList:TextureDetail", "TdStringList:VSync"})
        if (same_text(markup, "<" + std::string(name) + ">")) return true;
    return false;
}

void disable_options(Runtime& rt, Object* widget) {
    const auto children = apt::property(widget, "Children");
    for (int32_t i = 0; i < children.array().num; ++i) {
        auto* child = children.element(i).object();
        if (!child) continue;
        const auto bound = binding(child, "DataSource");
        const auto* markup = bound.base ? bound.at<ScriptArray>("MarkupString") : nullptr;
        if (markup && without_effect(str_get(*markup))) rt.ops(child).set_enabled(rt, child, false, 0);
        disable_options(rt, child);
    }
}

// ---- natives of the client ----


void FindDataStore(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    const Name tag = vm.get_name(f);
    vm.get_object(f);  // the player: there is one
    vm.finish(f);
    if (r) put_object(r, find_store(self, names().str(tag)));
}
Runtime*& owner() {
    static Runtime* runtime = nullptr;
    return runtime;
}
void CreateDataStore(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    auto* type = static_cast<Class*>(vm.get_object(f));
    vm.finish(f);
    auto* store = owner() ? create_store(*owner(), self, type) : nullptr;
    if (r) put_object(r, store);
}
void RegisterDataStore(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    auto* store = vm.get_object(f);
    auto* player = vm.get_object(f);
    vm.finish(f);
    const bool done = owner() && add_store(*owner(), self, store, player);
    if (r) put_bool(r, done);
}
void UnregisterDataStore(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    auto* store = vm.get_object(f);
    vm.finish(f);
    const bool done = owner() && remove_store(*owner(), self, store);
    if (r) put_bool(r, done);
}
void FindPlayerDataStoreIndex(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    auto* player = vm.get_object(f);
    vm.finish(f);
    const auto groups = apt::property(self, "PlayerDataStores");
    int32_t found = -1;
    for (int32_t i = 0; i < groups.array().num && found < 0; ++i)
        if (groups.element(i).field("PlayerOwner").object() == player) found = i;
    if (r) put_int(r, found);
}


// ---- the table that the other parts see ----

Target target(Runtime& rt, Object* self, const std::string& field) {
    Target at;
    if (!provider(self).parse(rt, self, field, at)) at = {};
    return at;
}
bool get(Runtime& rt, Object* self, const std::string& field, FieldValue& out) {
    const auto at = target(rt, self, field);
    return at.provider && provider(at.provider).get(rt, at.provider, at.field, at.index, out);
}
bool set(Runtime& rt, Object* self, const std::string& field, const FieldValue& value) {
    const auto at = target(rt, self, field);
    if (!at.provider) return false;
    const auto& to = provider(at.provider);
    return to.writable(rt, at.provider) && to.set(rt, at.provider, at.field, at.index, value);
}
bool rows(Runtime& rt, Object* self, const std::string& field, std::vector<int32_t>& out) {
    auto* list = provider(self).resolve_list(rt, self, field);  // a store gets the whole field (154)
    return list && provider(list).rows(rt, list, field, out);
}
bool cell(Runtime& rt, Object* self, const std::string& field, int32_t row, Name tag, FieldValue& out) {
    auto* list = provider(self).resolve_list(rt, self, field);
    return list && provider(list).cell(rt, list, field, row, tag, out);
}
bool enabled(Runtime& rt, Object* self, const std::string& field, int32_t row) {
    auto* list = provider(self).resolve_list(rt, self, field);
    return !list || provider(list).enabled(rt, list, field, row);
}
bool sorts(Runtime& rt, Object* self, const std::string& field) {
    auto* list = provider(self).resolve_list(rt, self, field);
    return list && provider(list).sorts(field);
}
void registered(Runtime& rt, Object* self, Object* player) { provider(self).registered(rt, self, player); }
void unregistered(Runtime& rt, Object* self, Object* player) { provider(self).unregistered(rt, self, player); }

}  // namespace

// 00cab3f0
void Runtime::bind(Object* widget, const char* binding_property) {
    const auto bound = binding(widget, binding_property);
    if (!bound.base) return;
    unbind(widget, binding_property);
    std::memcpy(bound.at<uint8_t>("Subscriber"), &widget, sizeof widget);
    std::string tag, field;
    if (!one_markup(str_get(*bound.at<ScriptArray>("MarkupString")), tag, field)) return;
    auto* scene = world.get_object(widget, "OwnerScene");
    auto* store = this->store("<" + tag + ":" + field + ">", scene, nullptr);
    if (!store) return;
    std::memcpy(bound.at<uint8_t>("ResolvedDataStore"), &store, sizeof store);
    const Name store_name = names().make_split(tag), field_name = names().make_split(field);
    std::memcpy(bound.at<uint8_t>("DataStoreName"), &store_name, sizeof store_name);
    std::memcpy(bound.at<uint8_t>("DataStoreField"), &field_name, sizeof field_name);
    tell(*this, store, "SubscriberAttached", widget);
}

// 00ca9980
void Runtime::unbind(Object* widget, const char* binding_property) {
    const auto bound = binding(widget, binding_property);
    if (!bound.base) return;
    Object *subscriber = nullptr, *store = nullptr;
    std::memcpy(&subscriber, bound.at<uint8_t>("Subscriber"), sizeof subscriber);
    std::memcpy(&store, bound.at<uint8_t>("ResolvedDataStore"), sizeof store);
    if (subscriber && store) tell(*this, store, "SubscriberDetached", subscriber);
    std::memset(bound.at<uint8_t>("ResolvedDataStore"), 0, sizeof store);
}

bool start_data(Runtime& rt, Object* player, std::string* error) {
    owner() = &rt;
    if (!rt.stores) {
        const auto name = rt.world.linker().find_class("Engine.DataStoreClient");
        if (!name) {
            if (error) *error = "interface: no class Engine.DataStoreClient";
            return false;
        }
        rt.stores = make(rt, "Engine.DataStoreClient", rt.interaction);
    }
    if (!start_online(rt, error)) return false;
    start_stores(rt, rt.stores, player);
    return true;
}
Runtime* data_runtime() { return owner(); }
void stop_data(Runtime& rt) {
    if (owner() == &rt) owner() = nullptr;
    forget_save(rt);
    forget_skin();
}

void add_data(Runtime& rt) {
    add_stores(rt);
    add_resources(rt);
    add_fields(rt);
    add_profile(rt);
    add_online(rt);
    add_styles(rt);
    rt.impl().scene_shown = [](Runtime& r, Object* scene) {
        disable_options(r, scene);
        pad_page_shown(r, scene);
    };
    rt.impl().label_text = pad_label;
    StoreOps ops;
    ops.get = get;
    ops.set = set;
    ops.rows = rows;
    ops.enabled = enabled;
    ops.cell = cell;
    ops.sorts = sorts;
    ops.registered = registered;
    ops.unregistered = unregistered;
    store_class(rt, "Engine.UIDataProvider", ops);
    static const struct { const char* name; NativeFn run; } natives[] = {
        {"FindDataStore", FindDataStore}, {"CreateDataStore", CreateDataStore},
        {"RegisterDataStore", RegisterDataStore}, {"UnregisterDataStore", UnregisterDataStore},
        {"FindPlayerDataStoreIndex", FindPlayerDataStoreIndex}};
    for (const auto& native : natives)
        rt.vm.register_native(std::string("Engine.DataStoreClient.") + native.name, native.run);
    // The scripts reach the stores of the menus through this, also when they apply the options.
    rt.vm.register_native("Engine.UIInteraction.GetDataStoreClient", [](Vm& vm, Frame& f, Object*, uint8_t* result) {
        vm.finish(f);
        auto* client = owner() ? owner()->stores : nullptr;
        if (result) std::memcpy(result, &client, sizeof client);
    });
}

}  // namespace amr::ui
