// What a widget shows can come from a data store. Its scripts change the source, and the store tells of a new value.
// The functions of the interface UIDataStoreSubscriber, which the PC keeps in a table of its own for each class.
#include "core/ui/base.h"
#include "core/ui/data.h"

namespace amr::ui {
namespace {

Runtime* running = nullptr;

const char* source_of(Object* o) {
    for (const char* name : {"DataSource", "CaptionDataSource", "ImageDataSource"})
        if (apt::find_property(o->cls, name)) return name;
    return nullptr;
}
ScriptArray* markup_of(Object* o) {
    const char* name = source_of(o);
    const auto text = name ? apt::property(o, name).field("MarkupString") : apt::Value{};
    return text.data ? reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(text.data)) : nullptr;
}

// 0x00c655a0, 0x00c60060, 0x00c6cd90. From 100 on it is the tool tip or the context menu, which the console never shows.
bool refresh(Runtime& r, Object* o, int32_t binding) {
    bool handled = false;
    if (delegate_call(r, o, "OnRefreshSubscriberValue", {o, binding}, &handled) && handled) return true;
    if (binding > 99 || !r.world.get_bool(o, "bInitialized")) return false;
    r.bind(o, source_of(o));
    if (const auto& ops = r.ops(o); ops.show_value) ops.show_value(r, o);
    return true;
}
// 0x00c82170, 0x00c7eaa0
void clear(Runtime& r, Object* o) {
    r.unbind(o, source_of(o));
}

// 0x00c65530, 0x00c65bc0, 0x00c65810, 0x012730c0
void SetDataStoreBinding(Vm& vm, Frame& f, Object* self, uint8_t*) {
    auto text = vm.get_str(f);
    int32_t binding = vm.get_int(f);
    if (!vm.last_parm_given()) binding = -1;
    vm.finish(f);
    auto* markup = markup_of(self);
    if (running->impl().label_text) text = running->impl().label_text(*running, self, text);
    if (!markup || same_text(str_get(*markup), text)) return;  // 0x0045add0 compares letters of any case
    str_set(*markup, text);
    if (const auto& ops = running->ops(self); ops.refresh_value) ops.refresh_value(*running, self, binding);
}
// 0x00c5fee0, 0x00c60020, 0x00c5ff20, 0x0126c1b0
void GetDataStoreBinding(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    int32_t binding = vm.get_int(f);
    if (!vm.last_parm_given()) binding = -1;
    vm.finish(f);
    const auto* markup = markup_of(self);
    if (out) put_str(out, markup && binding < 100 ? str_get(*markup) : std::string());
}
void RefreshSubscriberValue(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    int32_t binding = vm.get_int(f);
    if (!vm.last_parm_given()) binding = -1;
    vm.finish(f);
    const auto& ops = running->ops(self);
    const bool done = ops.refresh_value && ops.refresh_value(*running, self, binding);
    if (out) put_bool(out, done);
}

// 0x00c568e0, 0x00c56a50, 0x00c56940, 0x012682d0: the store has another value.
void NotifyDataStoreValueUpdated(Vm& vm, Frame& f, Object* self, uint8_t*) {
    auto* store = vm.get_object(f);
    vm.get_bool(f);
    const Name field = vm.get_name(f);
    vm.get_object(f);
    vm.get_int(f);
    vm.finish(f);
    const char* name = source_of(self);
    if (!name) return;
    const auto source = apt::property(self, name);
    if (apt::find_property(self->cls, "CellTag") && (source.field("ResolvedDataStore").object() != store ||
        (!field.none() && source.field("DataStoreField").as<Name>(PropKind::Name) != field))) return;
    if (const auto& ops = running->ops(self); ops.refresh_value)
        ops.refresh_value(*running, self, source.field("BindingIndex").as<int32_t>(PropKind::Int));
}
void SaveSubscriberValue(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    ScriptArray spare{};
    vm.get_ref(f, reinterpret_cast<uint8_t*>(&spare));
    int32_t binding = vm.get_int(f);
    if (!vm.last_parm_given()) binding = -1;
    vm.finish(f);
    const auto& ops = running->ops(self);
    const bool done = ops.save_value && ops.save_value(*running, self, binding);
    if (out) put_bool(out, done);
}

// 1C0, 0x00c62680 and 0x00e9c400: the panel of the safe region lays itself out.
bool can_be_docked(const Object* o) { return !apt::is_a(o, "UISafeRegionPanel"); }
// UIObject.SetDockTarget 0x00c74ca0: false when nothing may change.
bool set_dock_target(Runtime& r, Object* o, uint8_t face, Object* target, uint8_t target_face) {
    auto& dock = dock_of(r, o);
    if (face >= FaceCount || target == o || !can_be_docked(o)) return false;
    const bool widget = is_widget(r, target);
    if (widget && target_face < FaceCount) {
        const auto& other = dock_of(r, target);
        if (other.target[target_face] == o && other.target_face[target_face] == face) return false;
    }
    auto* now = dock.target[face] == dock.owner ? nullptr : dock.target[face];  // 0x00c1f790: the scene reads as none
    if (now == target && dock.target_face[face] == target_face) return true;
    dock.target[face] = !target ? nullptr : widget ? target : dock.owner;  // 0x00c21930: the scene is the widget itself
    dock.target_face[face] = target_face;
    r.request(o, Runtime::Docking | Runtime::Positions);
    return true;
}
// UIObject 220, 0x00c56000 and 0x00c21990
bool set_dock_padding(Runtime& r, Object* o, uint8_t face, float value, uint8_t scale, bool change_scale) {
    auto& dock = dock_of(r, o);
    if (!can_be_docked(o) || !dock.owner || face >= FaceCount || scale > uint8_t(PadScale::PercentViewport)) return false;
    if (change_scale) dock.padding_scale[face] = PadScale(scale);
    set_padding(r, o, Face(face), value, PadScale(scale));
    r.request(o, Runtime::Docking | Runtime::Positions);
    return true;
}
// 0x00c74ca0, 0x00adf290
void SetDockTarget(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const uint8_t face = vm.get_byte(f);
    auto* target = vm.get_object(f);
    const uint8_t target_face = vm.get_byte(f);
    vm.finish(f);
    const bool done = set_dock_target(*running, self, face, target, target_face);
    if (out) put_bool(out, done);
}
// 0x00adf460: what is not given is 0
void SetDockPadding(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const uint8_t face = vm.get_byte(f);
    const float padding = vm.get_float(f);
    uint8_t scale = vm.get_byte(f);
    if (!vm.last_parm_given()) scale = 0;
    bool change_scale = vm.get_bool(f);
    if (!vm.last_parm_given()) change_scale = false;
    vm.finish(f);
    const bool done = set_dock_padding(*running, self, face, padding, scale, change_scale);
    if (out) put_bool(out, done);
}
// 0x00c56070
void SetDockParameters(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const uint8_t face = vm.get_byte(f);
    auto* target = vm.get_object(f);
    const uint8_t target_face = vm.get_byte(f);
    const float padding = vm.get_float(f);
    const uint8_t scale = vm.get_byte(f);
    const bool change_scale = vm.get_bool(f);
    vm.finish(f);
    const bool done = set_dock_target(*running, self, face, target, target_face) &&
                      set_dock_padding(*running, self, face, padding, scale, change_scale);
    if (out) put_bool(out, done);
}

}  // namespace

bool set_dock_parameters(Runtime& r, Object* o, Face face, Object* target, Face target_face, float padding) {
    return set_dock_target(r, o, face, target, target_face) && set_dock_padding(r, o, face, padding, 0, true);
}

bool dock_to(Runtime& r, Object* o, Face face, Object* target, Face target_face, float padding) {
    return o && set_dock_target(r, o, face, target, target_face) && set_dock_padding(r, o, face, padding, 0, false);
}

void add_bindings(Runtime& r) {
    running = &r;
    WidgetOps ops;
    ops.refresh_value = refresh;
    ops.clear_stores = clear;
    for (const char* path : {"Engine.UILabel", "Engine.UILabelButton", "Engine.UIImage"}) widget_class(r, path, ops);
    for (const std::string path : {"Engine.UILabel.", "Engine.UILabelButton.", "Engine.UIImage.", "Engine.UISlider.", "Engine.UIList.",
                                   "TdGame.UITdOptionButton."}) {
        r.vm.register_native(path + "SetDataStoreBinding", SetDataStoreBinding);
        r.vm.register_native(path + "GetDataStoreBinding", GetDataStoreBinding);
        r.vm.register_native(path + "RefreshSubscriberValue", RefreshSubscriberValue);
        if (path != "Engine.UIList.")  // widget_lists.cpp has it
            r.vm.register_native(path + "NotifyDataStoreValueUpdated", NotifyDataStoreValueUpdated);
        r.vm.register_native(path + "SaveSubscriberValue", SaveSubscriberValue);
    }
    r.vm.register_native("Engine.UIObject.SetDockTarget", SetDockTarget);
    r.vm.register_native("Engine.UIObject.SetDockPadding", SetDockPadding);
    r.vm.register_native("Engine.UIObject.SetDockParameters", SetDockParameters);
}

}  // namespace amr::ui
