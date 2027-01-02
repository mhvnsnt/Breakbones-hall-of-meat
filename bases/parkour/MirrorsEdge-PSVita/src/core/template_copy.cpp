#include "template_copy.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>

#include "departures.h"
#include "host_checks.h"
#include "linker.h"
#include "props.h"
#include "vm.h"
#include "world.h"

namespace amr {

#if !ME_HOST_CHECKS
bool template_list_slow = false;
#else
bool template_list_slow = std::getenv("ME_TEMPLATE_LIST_SLOW") != nullptr;
#endif

namespace {
// Animation graph templates contain large arrays of scalars and vectors.
// Only object/component slots participate in instancing. Keep the exact
// depth-first property order (including cycles through already cloned nodes).
// Flatten fixed offsets only. A dynamic array keeps its element descriptor
// and is traversed from the current instance at the point it occurs.
struct TemplateSlots {
    struct Slot {
        size_t offset;
        const Property* element;
        int stride;
    };
    using List = std::vector<Slot>;
    const World* world = nullptr;
    uint32_t owner = 0;
    uint64_t revision = 0;
    bool copies = false;  // aim_copies when the layouts were made
    std::unordered_map<const Struct*, List> layouts;
    std::unordered_map<const Property*, List> elements;

    void append(List& slots, const Property* p, size_t offset) {
        if (p->pk != PropKind::Object && p->pk != PropKind::Component &&
            p->pk != PropKind::Struct && p->pk != PropKind::Array) return;
        const int stride = p->array_dim > 1 ? prop_element_stride(p) : 0;
        for (int i = 0; i < p->array_dim; ++i, offset += stride) {
            if (p->pk == PropKind::Object || p->pk == PropKind::Component) {
                slots.push_back({offset, nullptr, 0});
            } else if (p->pk == PropKind::Struct) {
                auto* type = static_cast<ScriptStruct*>(prop_struct_type(p));
                if (type && !type->trivial_copy)
                    for (const auto& field : layout(type))
                        slots.push_back({offset + field.offset, field.element, field.stride});
            } else if (p->pk == PropKind::Array) {
                auto* inner = prop_inner(p);
                if (!inner || (inner->pk != PropKind::Object && inner->pk != PropKind::Component &&
                               inner->pk != PropKind::Array && inner->pk != PropKind::Struct)) continue;
                const int step = prop_element_stride(inner);
                if (step > 0) slots.push_back({offset, inner, step});
            }
        }
    }

    const List& layout(const Struct* type) {
        auto [it, fresh] = layouts.try_emplace(type);
        auto& slots = it->second;  // References survive nested map insertions.
        if (!fresh) return slots;
        // What stays with the template is not a part of the copy.
        const auto* poses = world && type->kind == ObjKind::Class ? world->aim_poses(static_cast<const Class*>(type)) : nullptr;
        for (auto* field : type->all_props)
            if (!poses || (field != poses->profiles && field != poses->source)) append(slots, field, field->offset);
        return slots;
    }

    template<class Remap>
    void visit(const List& slots, uint8_t* base, Remap& remap) {
        for (const auto& slot : slots) {
            auto* value = base + slot.offset;
            if (slot.element) {
                const auto& array = *reinterpret_cast<const ScriptArray*>(value);
                if (array.num <= 0) continue;
                auto [it, fresh] = elements.try_emplace(slot.element);
                auto& nested = it->second;
                if (fresh) append(nested, slot.element, 0);
                if (!nested.empty())
                    for (int j = 0; j < array.num; ++j)
                        visit(nested, static_cast<uint8_t*>(array.data) + size_t(j) * slot.stride, remap);
            } else {
                Object* original;
                std::memcpy(&original, value, sizeof original);
                if (!original) continue;
                Object* copy = remap(remap, original);
                if (copy != original) std::memcpy(value, &copy, sizeof copy);
            }
        }
    }
};

TemplateSlots& template_slots(World& world) {
    // Only immutable descriptors cross calls. Drop all of them before
    // touching a different world or after linked objects have left.
    static thread_local TemplateSlots slots;
    if (slots.owner != world.generation() || slots.revision != object_generation() || slots.copies != aim_copies) {
        slots.layouts.clear();
        slots.elements.clear();
        slots.owner = world.generation();
        slots.revision = object_generation();
        slots.copies = aim_copies;
    }
    slots.world = &world;
    return slots;
}
}  // namespace

// Follows the walk of instance_template_children over the template alone. The
// new objects are numbers here.
struct TemplateCopies::Builder {
    World& world;
    List& list;
    const Class* child_class;
    TemplateSlots& slots = template_slots(world);
    std::unordered_map<const Object*, uint32_t> instances{};

    bool add(const void* value, Kind kind, size_t offset, uint32_t base, uint32_t to) {
        if (offset >= (1u << 29) || base > 0xffff || to > 0xffff || list.steps.size() >= 0xffff) return false;
        list.steps.push_back({value, uint32_t(offset) | uint32_t(kind) << 29, uint16_t(base), uint16_t(to)});
        return true;
    }
    int32_t offset_of(const Object* o, const char* name) {
        const auto* p = world.prop_of(const_cast<Object*>(o), name);
        return p && (p->pk == PropKind::Object || p->pk == PropKind::Component) ? p->offset : -1;
    }

    // Number of the copy of `ref`, or -1: it stays. False: no list.
    bool remap(Object* ref, int& copy) {
        copy = -1;
        if (!ref->id) return false;  // Made at run time: it can go at any time.
        if (auto it = instances.find(ref); it != instances.end()) return copy = int(it->second), true;
        if (!ref->outer || !ref->cls || !ref->props || ref->kind != ObjKind::Object) return true;
        if (child_class && !ref->is_a(child_class)) return true;
        int outer;
        if (!remap(ref->outer, outer)) return false;
        if (outer < 0) return true;
        const uint32_t number = uint32_t(list.parts.size());
        list.parts.push_back({ref, ref->outer, uint32_t(outer), offset_of(ref, "Outer"), offset_of(ref, "Owner"),
                              offset_of(ref, "ObjectArchetype")});
        if (!add(nullptr, Create, 0, 0, number)) return false;
        instances.emplace(ref, number);
        if (!visit(slots.layout(ref->cls), ref->props, 0, list.bases++, number)) return false;
        copy = int(number);
        return add(nullptr, Finish, 0, 0, number);
    }
    // `inside`: the values are elements of an array, not those of the object.
    bool visit(const TemplateSlots::List& layout, const uint8_t* values, size_t offset, uint32_t base, uint32_t part,
               bool inside = false) {
        for (const auto& slot : layout) {
            const size_t at = offset + slot.offset;
            if (slot.element) {
                const auto& array = *reinterpret_cast<const ScriptArray*>(values + at);
                auto [it, fresh] = slots.elements.try_emplace(slot.element);
                if (fresh) slots.append(it->second, slot.element, 0);
                const auto& nested = it->second;  // References survive insertions.
                if (nested.empty()) continue;
                if (!add(reinterpret_cast<const void*>(intptr_t(array.num)), Array, at, base, part)) return false;
                if (array.num <= 0) continue;
                const uint32_t elements = list.bases++;
                for (int j = 0; j < array.num; ++j)
                    if (!visit(nested, static_cast<const uint8_t*>(array.data), size_t(j) * size_t(slot.stride), elements,
                               part, true))
                        return false;
                continue;
            }
            const auto& owner = list.parts[part];
            if (part && !inside && (int64_t(at) == owner.outer_at || int64_t(at) == owner.owner_at)) {
                if (!add(nullptr, Outer, at, base, part)) return false;
                continue;
            }
            Object* ref;
            std::memcpy(&ref, values + at, sizeof ref);
            int copy = -1;
            if (ref && !remap(ref, copy)) return false;
            if (!add(ref, copy < 0 ? Stay : Point, at, base, copy < 0 ? 0 : uint32_t(copy))) return false;
        }
        return true;
    }
    bool build(Object* model) {
        list.bases = 1;
        list.parts.push_back({model, nullptr, 0, -1, -1, offset_of(model, "ObjectArchetype")});
        for (Object* base = model; base && instances.emplace(base, 0).second; base = base->archetype) {
            if (!base->id) return false;
            list.archetypes.push_back(base);
        }
        return visit(slots.layout(model->cls), model->props, 0, 0, 0);
    }
};

// ME_CHECK_TEMPLATE_LIST=1: does the walk beside each copy by a list. It takes
// the objects that the list made instead of new ones, and compares each
// reference, the order of the objects and the report of what can leave.
struct TemplateCopies::Check {
    static bool on() {
#if !ME_HOST_CHECKS
        return false;
#else
        static const bool wanted = std::getenv("ME_CHECK_TEMPLATE_LIST") != nullptr;
        return wanted;
#endif
    }
    const Class* child_class;
    std::vector<Object*> former{};  // the references of the root before the copy
    TemplateSlots slots{};
    std::unordered_map<const Object*, Object*> instances{};
    const std::vector<Object*>* made = nullptr;
    size_t next = 1;
    uint64_t references = 0;

    static void require(bool same, const Object* o, const char* what) {
        if (!same) throw std::runtime_error("template list: " + std::string(what) + " differs in " + o->path());
    }
    Object* remap(Object* ref) {
        if (auto it = instances.find(ref); it != instances.end()) return it->second;
        if (!ref || !ref->outer || !ref->cls || !ref->props || ref->kind != ObjKind::Object) return ref;
        if (child_class && !ref->is_a(child_class)) return ref;
        Object* outer = remap(ref->outer);
        if (outer == ref->outer) return ref;
        require(next < made->size(), outer, "number of objects");
        Object* child = (*made)[next++];
        require(child->cls == ref->cls && child->outer == outer && child->name == ref->name &&
                child->archetype == ref, child, "object");
        instances.emplace(ref, child);
        compare(child, ref);
        return child;
    }
    // Without a model, `o` is the root.
    void compare(Object* o, Object* model) {
        const auto* base = o->props;
        auto place = [&](const Property* p) { return p ? size_t(p->offset) : SIZE_MAX; };
        const size_t outer_at = model ? place(o->cls->find_prop(names().make("Outer"))) : SIZE_MAX;
        const size_t owner_at = model ? place(o->cls->find_prop(names().make("Owner"))) : SIZE_MAX;
        const size_t archetype_at = place(o->cls->find_prop(names().make("ObjectArchetype")));
        size_t seen = 0;
        slot_by_slot(slots.layout(o->cls), o->props, model ? model->props : nullptr,
                     [&](const uint8_t* now, const uint8_t* then) {
            const size_t at = size_t(now - base);
            const bool direct = now >= base && at < size_t(o->props_size);
            Object* is;
            std::memcpy(&is, now, sizeof is);
            Object* was = nullptr;
            if (then) std::memcpy(&was, then, sizeof was);
            else was = former.at(seen++);
            if (direct && model && (at == outer_at || at == owner_at)) was = o->outer;
            Object* expected = was ? remap(was) : nullptr;
            require(!expected || !can_outlive(o, expected) || (o->lifetime & kHolder), o, "report of a reference");
            if (direct && at == archetype_at) expected = model ? model : is;
            require(is == expected, o, "reference");
            ++references;
        });
    }
    template<class Each>
    void slot_by_slot(const TemplateSlots::List& layout, const uint8_t* now, const uint8_t* then, const Each& each) {
        for (const auto& slot : layout) {
            if (!slot.element) {
                each(now + slot.offset, then ? then + slot.offset : nullptr);
                continue;
            }
            const auto& array = *reinterpret_cast<const ScriptArray*>(now + slot.offset);
            const auto* model = then ? reinterpret_cast<const ScriptArray*>(then + slot.offset) : nullptr;
            if (model && model->num != array.num) throw std::runtime_error("template list: length of an array");
            auto [it, fresh] = slots.elements.try_emplace(slot.element);
            if (fresh) slots.append(it->second, slot.element, 0);
            for (int j = 0; j < array.num && !it->second.empty(); ++j)
                slot_by_slot(it->second, static_cast<const uint8_t*>(array.data) + size_t(j) * size_t(slot.stride),
                             model ? static_cast<const uint8_t*>(model->data) + size_t(j) * size_t(slot.stride) : nullptr,
                             each);
        }
    }
    void before(Object* root) {
        slot_by_slot(slots.layout(root->cls), root->props, nullptr, [&](const uint8_t* now, const uint8_t*) {
            Object* ref;
            std::memcpy(&ref, now, sizeof ref);
            former.push_back(ref);
        });
    }
    void after(Object* root, Object* model, const std::vector<Object*>& objects) {
        made = &objects;
        for (Object* base = model; base && instances.emplace(base, root).second; base = base->archetype) {}
        compare(root, nullptr);
        require(next == made->size(), root, "number of objects");
        const auto at = root->cls->find_prop(names().make("ObjectArchetype"));
        Object* archetype = model;
        if (at) std::memcpy(&archetype, root->props + at->offset, sizeof archetype);
        require(archetype == model, root, "archetype");
        static uint64_t copies = 0, objects_made = 0, all = 0;
        copies += 1, objects_made += objects.size() - 1, all += references;
        struct Report {
            ~Report() {
                std::fprintf(stderr, "template list check: %llu copies, %llu objects, %llu references, 0 differences\n",
                             (unsigned long long)copies, (unsigned long long)objects_made, (unsigned long long)all);
            }
        };
        static Report report;
    }
};

bool TemplateCopies::fits(const List& list, Object* root) {
    const auto within = [&](const Object* o) {
        for (; o; o = o->outer)
            for (const auto* base : list.archetypes) if (o == base) return true;
        return false;
    };
    const Object* model = list.archetypes.front();
    for (const auto* base : list.archetypes) {
        if (model != base) return false;
        model = model->archetype;
    }
    if (root->cls != list.parts.front().model->cls || !root->props || within(root)) return false;
    // The root is checked by its own values, the others by those of the
    // template, which each new object receives.
    bases_.resize(list.bases);
    bases_[0] = root->props;
    uint32_t base = 1;
    for (const auto& step : list.steps) {
        const auto kind = step.kind();
        if (kind == Create) {
            const auto& part = list.parts[step.to];
            if (!part.model->props || part.model->outer != part.outer) return false;
            bases_[base++] = part.model->props;
        } else if (kind == Stay || kind == Point) {
            const void* value;
            std::memcpy(&value, bases_[step.base] + step.offset(), sizeof value);
            if (value == step.value) continue;
            // The caller has set some of the root, like its Outer. A value
            // from outside the template stays.
            if (kind == Point || step.base || within(static_cast<const Object*>(value))) return false;
        } else if (kind == Array) {
            const auto& array = *reinterpret_cast<const ScriptArray*>(bases_[step.base] + step.offset());
            if (array.num != int32_t(reinterpret_cast<intptr_t>(step.value))) return false;
            if (array.num > 0) bases_[base++] = static_cast<uint8_t*>(array.data);
        }
    }
    return true;
}

void TemplateCopies::run(const List& list, Object* root) {
    bases_.resize(list.bases);
    owners_.resize(list.bases);
    made_.resize(list.parts.size());
    bases_[0] = root->props;
    owners_[0] = made_[0] = root;
    uint32_t base = 1;
    for (const auto& step : list.steps) {
        switch (step.kind()) {
        case Stay:
        case Outer: {
            if (step.kind() == Stay && !step.value && step.base) break;
            const Object* value;
            std::memcpy(&value, bases_[step.base] + step.offset(), sizeof value);
            note_reference(owners_[step.base], value);
            break;
        }
        case Point: {
            Object* value = made_[step.to];
            std::memcpy(bases_[step.base] + step.offset(), &value, sizeof value);
            note_reference(owners_[step.base], value);
            break;
        }
        case Array: {
            const auto& array = *reinterpret_cast<const ScriptArray*>(bases_[step.base] + step.offset());
            if (array.num <= 0) break;
            owners_[base] = owners_[step.base];
            bases_[base++] = static_cast<uint8_t*>(array.data);
            break;
        }
        case Create: {
            const auto& part = list.parts[step.to];
            Object* child = world_.new_subobject_at(part.model, made_[part.to], part.outer_at, part.owner_at);
            made_[step.to] = child;
            owners_[base] = child;
            bases_[base++] = child->props;
            break;
        }
        case Finish: {
            const auto& part = list.parts[step.to];
            if (part.archetype_at >= 0) store_reference(made_[step.to], part.archetype_at, part.model);
            break;
        }
        }
    }
    const auto& part = list.parts.front();
    if (part.archetype_at >= 0) store_reference(root, part.archetype_at, part.model);
}

bool TemplateCopies::copy(Object* root, Object* model, const Class* child_class) {
    if (copy_slow || !model->id || !model->cls || !model->props || root == model) return false;
    // A link only adds objects. A departure can recycle the addresses in a
    // list. Values (including references) are still checked by fits on every use.
    if (revision_ != object_generation() || copies_ != aim_copies) {
        lists_.clear();
        copies_ = aim_copies;
        revision_ = object_generation();
    }
    // Most templates of a level are copied once. The second copy makes the list.
    const auto [at, first] = lists_.try_emplace(Key{model, child_class});
    auto& list = at->second;
    if (first || list.never) return false;
    if (!list.made) {
        list.made = true;
        if (!Builder{world_, list, child_class}.build(model)) {
            list = {};
            list.never = true;
            return false;
        }
        list.steps.shrink_to_fit();
        list.parts.shrink_to_fit();
        list.archetypes.shrink_to_fit();
    }
    if (!fits(list, root)) {
        ++refused_;
        return false;
    }
    ++used_;
    if (!Check::on()) return run(list, root), true;
    Check check{child_class};
    check.slots.world = &world_;
    check.before(root);
    run(list, root);
    check.after(root, model, made_);
    return true;
}

size_t TemplateCopies::lists() const {
    size_t n = 0;
    for (const auto& row : lists_) n += row.second.made && !row.second.never;
    return n;
}

size_t TemplateCopies::bytes() const {
    size_t n = 0;
    for (const auto& row : lists_)
        n += sizeof row + row.second.steps.capacity() * sizeof(Step) + row.second.parts.capacity() * sizeof(Part) +
             row.second.archetypes.capacity() * sizeof(Object*);
    return n;
}

void World::instance_template_children(Object* instance, Object* model, const Class* child_class) {
    if (!instance || !model) return;
    if (!template_list_slow) {
        if (!template_copies_) template_copies_ = std::make_unique<TemplateCopies>(*this);
        if (template_copies_->copy(instance, model, child_class)) return;
    }
    std::unordered_map<Object*, Object*> instances;
    for (Object* base = model; base && instances.emplace(base, instance).second; base = base->archetype) {}
    auto& slots = template_slots(*this);
    auto visit = [&](Object* object, auto& remap) {
        auto report = [&](auto&, Object* ref) -> Object* {
            Object* copy = remap(remap, ref);
            note_reference(object, copy);
            return copy;
        };
        if (object->cls && object->props)
            slots.visit(slots.layout(object->cls), object->props, report);
    };
    auto remap = [&](auto& self, Object* ref) -> Object* {
        if (auto it = instances.find(ref); it != instances.end()) return it->second;
        if (!ref || !ref->outer || !ref->cls || !ref->props || ref->kind != ObjKind::Object) return ref;
        if (child_class && !ref->is_a(child_class)) return ref;
        Object* outer = self(self, ref->outer);
        if (outer == ref->outer) return ref;
        Object* child = new_tree_part(ref, outer);
        instances.emplace(ref, child);
        visit(child, self);
        set_object(child, "ObjectArchetype", ref);
        return child;
    };
    visit(instance, remap);
    set_object(instance, "ObjectArchetype", model);
}

}  // namespace amr
