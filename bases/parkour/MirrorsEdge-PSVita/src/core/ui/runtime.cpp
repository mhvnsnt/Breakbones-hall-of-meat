#include "core/ui/base.h"
#include "core/ui/shelf.h"
#include "core/ui/text_property.h"

#include <algorithm>
#include <cstring>
#include <functional>

namespace amr::ui {
namespace {

// A null entry takes the one of the super class.
template<class Ops>
void inherit(Ops& ops, const Ops& super) {
    static_assert(sizeof(Ops) % sizeof(void (*)()) == 0, "a table holds function pointers only");
    constexpr size_t count = sizeof(Ops) / sizeof(void (*)());
    void (*own[count])();
    void (*from[count])();
    std::memcpy(own, &ops, sizeof ops);
    std::memcpy(from, &super, sizeof super);
    for (size_t i = 0; i < count; ++i)
        if (!own[i]) own[i] = from[i];
    std::memcpy(&ops, own, sizeof ops);
}

template<class Ops>
const Ops& merged(const Class* type, const std::unordered_map<std::string, Ops>& tables,
                  std::unordered_map<const Class*, std::unique_ptr<Ops>>& cache) {
    auto& slot = cache[type];
    if (slot) return *slot;
    auto ops = std::make_unique<Ops>();
    for (auto* base = type; base; base = base->super_class())
        if (const auto it = tables.find(base->path()); it != tables.end()) inherit(*ops, it->second);
    slot = std::move(ops);
    return *slot;
}

int32_t offset_of(const Class* type, const char* name, int32_t size, std::string* error) {
    const auto* property = apt::find_property(type, name);
    if (property && property->size() == size) return property->offset;
    if (error->empty()) *error = std::string(name) + " has another layout";
    return 0;
}

}  // namespace

Runtime::Runtime(World& world, Vm& vm) : world(world), vm(vm), impl_(std::make_unique<Impl>()) {}
Runtime::~Runtime() {
    for (const auto& native : impl_->before) vm.register_native(native.first, native.second);
}

void widget_class(Runtime& r, const char* path, const WidgetOps& ops) {
    auto& table = r.impl().widget_tables[path];
    WidgetOps both = ops;
    inherit(both, table);
    table = both;
}

void store_class(Runtime& r, const char* path, const StoreOps& ops) {
    auto& table = r.impl().store_tables[path];
    StoreOps both = ops;
    inherit(both, table);
    table = both;
}

const WidgetOps& Runtime::ops(const Object* widget) {
    return merged(widget->cls, impl_->widget_tables, impl_->widgets);
}

const StoreOps& Runtime::store_ops(const Object* store) {
    return merged(store->cls, impl_->store_tables, impl_->data);
}

bool Runtime::bind_layout(std::string* error) {
    auto& i = *impl_;
    auto& linker = vm.linker();
    auto* screen = linker.find_class("Engine.UIScreenObject");
    i.widget_type = linker.find_class("Engine.UIObject");
    i.scene_type = linker.find_class("Engine.UIScene");
    if (!screen || !i.widget_type || !i.scene_type) {
        *error = "the interface classes are not linked";
        return false;
    }
    auto& f = i.fields;
    std::string bad;
    f.position = offset_of(screen, "Position", sizeof(Bounds), &bad);
    f.children = offset_of(screen, "Children", sizeof(ScriptArray), &bad);
    f.owner = offset_of(i.widget_type, "Owner", sizeof(Object*), &bad);
    f.owner_scene = offset_of(i.widget_type, "OwnerScene", sizeof(Object*), &bad);
    f.dock = offset_of(i.widget_type, "DockTargets", sizeof(DockingSet), &bad);
    f.bounds = offset_of(i.widget_type, "RenderBounds", 4 * sizeof(float), &bad);
    f.vertices = offset_of(i.widget_type, "RenderBoundsVertices", 8 * sizeof(float), &bad);
    f.client = offset_of(i.scene_type, "SceneClient", sizeof(Object*), &bad);
    f.viewport = offset_of(i.scene_type, "CurrentViewportSize", 2 * sizeof(float), &bad);
    const struct { const char* name; const Property** to; } flags[] = {
        {"bUpdateDockingStack", &f.docking},      {"bUpdateScenePositions", &f.positions},
        {"bUpdateNavigationLinks", &f.navigation}, {"bUpdatePrimitiveUsage", &f.primitives},
        {"bRefreshWidgetStyles", &f.styles},      {"bRefreshStringFormatting", &f.formatting},
        {"bIssuedPreRenderCallback", &f.pre_rendered}, {"bResolvingScenePositions", &f.resolving}};
    for (const auto& flag : flags) {
        *flag.to = apt::find_property(i.scene_type, flag.name);
        if ((!*flag.to || (*flag.to)->pk != PropKind::Bool) && bad.empty()) bad = flag.name;
    }
    auto& t = i.types;
    const struct { const char* path; Class** to; } types[] = {
        {"Engine.UIState_Enabled", &t.enabled},          {"Engine.UIState_Disabled", &t.disabled},
        {"Engine.UIState_Focused", &t.focused},          {"Engine.UIState_Active", &t.active},
        {"Engine.UIState_Pressed", &t.pressed},          {"Engine.UIEvent", &t.event},
        {"Engine.UIEvent_OnEnterState", &t.enter},       {"Engine.UIEvent_OnLeaveState", &t.leave},
        {"Engine.UIEvent_Initialized", &t.initialized},  {"Engine.UIEvent_State", &t.state_event},
        {"Engine.UIStateSequence", &t.state_sequence},   {"Engine.UIAction", &t.action},
        {"Engine.SequenceAction", &t.sequence_action},   {"Engine.UIContextMenu", &t.context_menu}};
    for (const auto& type : types) {
        *type.to = linker.find_class(type.path);
        if (!*type.to && bad.empty()) bad = type.path;
    }
    if (!bad.empty()) *error = bad;
    return bad.empty();
}

// 0x00c7c280. The flags stay set until the next update of the scene.
void Runtime::request(Object* widget, uint32_t what) {
    auto* scene = scene_of(*this, widget);
    if (!scene) return;
    const auto& f = impl_->fields;
    if (what & Docking) set_scene_flag(scene, f.docking, true);
    if (what & Positions) set_scene_flag(scene, f.positions, true);
    if (what & Navigation) set_scene_flag(scene, f.navigation, true);
    if (what & Styles) set_scene_flag(scene, f.styles, true);
    if (what & Formatting) set_scene_flag(scene, f.formatting, true);
}

const float* Runtime::edges(const Object* widget) const {
    return reinterpret_cast<const float*>(widget->props + impl_->fields.bounds);
}

bool Runtime::delegate(Object* object, const char* name, const std::vector<uint8_t>& parameters, bool* result) {
    if (result) *result = false;
    const auto property = property_named(object, std::string("__") + name + "__Delegate");
    const auto bound = property.as<ScriptDelegate>(PropKind::Delegate);
    if (!bound.function.index) return false;
    auto* target = bound.object ? bound.object : object;
    return world.event_parms(
        target, names().str(bound.function).c_str(),
        [&](Function* fn, uint8_t* parms) {
            const size_t room = size_t(fn->parms_size);
            if (!parameters.empty()) std::memcpy(parms, parameters.data(), std::min(room, parameters.size()));
        },
        [&](Function* fn, const uint8_t* parms) {
            if (result && fn->return_prop && fn->return_prop->pk == PropKind::Bool)
                *result = bool_get(fn->return_prop, parms + fn->return_prop->offset);
        });
}

// A class can have got a component after the scene was saved: the widget then points at the one of its
// archetype. Each widget takes a copy, as the load of the PC does. The button bar has six buttons of that kind.
void own_components(Runtime& r, Object* made) {
    auto& vm = r.vm;
    auto* component = vm.linker().find_class("Core.Component");
    const std::function<void(Object*, const Object*)> own = [&](Object* o, const Object* model) {
        for (const auto* p : o->cls->all_props) {
            if (p->pk != PropKind::Object && p->pk != PropKind::Component) continue;
            for (int32_t i = 0; i < std::max(1, p->array_dim); ++i) {
                auto*& value = reinterpret_cast<Object**>(o->props + p->offset)[i];
                if (!value || !value->outer || !value->cls) continue;
                bool shared = value->outer == model;
                if (!model && component && value->is_a(component))
                    for (const auto* from = o->archetype; from && !shared; from = from->archetype) shared = value->outer == from;
                if (!shared) continue;
                const auto* from = value;
                value = vm.new_object(from->cls, o, from->name, from);
                own(value, from);
                vm.note_lifetime(value);
            }
        }
    };
    own(made, nullptr);
}

// 0x00c22c40: the scene of a package stays as it is, and the client works on a copy with all it holds.
Object* copy_scene(Runtime& r, Object* source) {
    if (r.impl().scene_wanted) r.impl().scene_wanted();
    auto& vm = r.vm;
    Vm::LeavingSpawn leaves(vm);  // MeMenus frees it when it is closed
    std::unordered_map<Object*, Object*> copies;
    std::vector<Object*> held;
    for (auto* o : vm.linker().objects()) {
        if (!o || o->package != source->package || o->is_field()) continue;
        for (auto* outer = o; outer; outer = outer->outer)
            if (outer == source) {
                held.push_back(o);
                break;
            }
    }
    const SceneLoan loan(vm, held);
    last_loan.scene = source->path();
    held.erase(std::remove_if(held.begin(), held.end(), [](const Object* o) { return !o->props; }), held.end());
    // Component creation assigns observable VM slots. Keep the order of the copies,
    // including outers made recursively. The lookup table is keyed by address.
    std::vector<Object*> ordered;
    ordered.reserve(held.size());
    const std::function<Object*(Object*)> copy = [&](Object* o) -> Object* {
        auto [it, fresh] = copies.try_emplace(o, nullptr);
        if (!fresh) return it->second;
        auto* outer = o == source ? r.client : copy(o->outer);
        auto* made = vm.new_object(o->cls, outer, o->name, o);
        made->archetype = o->archetype;
        ordered.push_back(made);
        return copies[o] = made;
    };
    for (auto* o : held) copy(o);
    const std::function<Object*(Object*)> moved = [&](Object* o) {
        const auto it = copies.find(o);
        return it == copies.end() ? o : it->second;
    };
    for (auto* o : ordered) {
        struct_remap_objects(o->cls, o->props, moved);
        for (const auto* p : o->cls->all_props)
            if (p->pk == PropKind::Delegate) {
                auto& bound = *reinterpret_cast<ScriptDelegate*>(o->props + p->offset);
                if (bound.object) bound.object = moved(bound.object);
            }
        vm.note_lifetime(o);
    }
    for (auto* o : ordered) own_components(r, o);
    return copies[source];
}

namespace {

// UIObject 120, the part that has nothing to do with states and styles.
void link_children(Runtime& r, Object* parent, Object* scene, Object* owner) {
    const auto& f = r.impl().fields;
    for (int32_t i = 0; i < children_of(r, parent).num; ++i) {
        auto* child = child_of(r, parent, i);
        if (!child) continue;
        dock_of(r, child).owner = child;  // 0x00c1f7d0
        std::memcpy(child->props + f.owner_scene, &scene, sizeof scene);
        std::memcpy(child->props + f.owner, &owner, sizeof owner);
        link_children(r, child, scene, child);
    }
}

}  // namespace

Object* Runtime::place(Object* source, float width, float height) {
    resize(width, height);
    auto* scene = copy_scene(*this, source);
    world.set_object(scene, "SceneClient", client);
    link_children(*this, scene, scene, nullptr);
    ops(scene).pre_render(*this, scene);
    rebuild_docking(*this, scene);
    resolve_positions(*this, scene);
    return scene;
}

void Runtime::resize(float width, float height) {
    viewport_[0] = width;
    viewport_[1] = height;
}

}  // namespace amr::ui
