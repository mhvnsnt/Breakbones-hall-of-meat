// Host-only probe for stream_identity.py. Hash reflected values rather than
// addresses, allocator capacity or padding. Slots come first, then VM creations.
// Dispatch counts and hashes are cumulative through each membership tick.
#pragma once
#include "core/me_sp01.h"
#include "core/props.h"
#include <cstdio>
#include <cstring>

namespace amr::verify {

struct Digest {
    uint64_t hash = 13;
    void add(uint64_t x) { hash = (hash ^ x) * 1099511628211ULL; }
    void bytes(const void* ptr, size_t n) {
        const auto* p = static_cast<const uint8_t*>(ptr);
        for (size_t i = 0; i < n; ++i) add(p[i]);
    }
    void call(Object* self, Function* fn) {
        add(fn->id);
        add(self ? self->id : -1);
        if (self && !self->id) {
            add(name_key(self->name));
            add(self->cls ? self->cls->id : 0);
        }
    }
};
inline thread_local Digest calls;
inline thread_local size_t count;
inline void dispatch(Object* self, Function* fn) { calls.call(self, fn); ++count; }

struct Graph : Digest {
    std::unordered_map<const Object*, uint64_t> ids;
    void obj(const Object* o) {
        if (!o) add(0);
        else if (auto it = ids.find(o); it != ids.end()) add(it->second);
        else { add(-1); add(name_key(o->name)); }
    }
    void value(const Property* p, const uint8_t* v) {
        int step = prop_element_stride(p);
        if (step <= 0) return;
        for (int i = 0; i < p->array_dim; ++i, v += step) {
            switch (p->pk) {
            case PropKind::Delegate:
                bytes(v + sizeof(Object*), sizeof(Name));
                [[fallthrough]];
            case PropKind::Object: case PropKind::Interface: case PropKind::Class: case PropKind::Component: {
                Object* o;
                std::memcpy(&o, v, sizeof o);
                obj(o);
                break;
            }
            case PropKind::Struct:
                if (auto* s = prop_struct_type(p)) props(s, v);
                break;
            case PropKind::Str: case PropKind::Array: {
                ScriptArray a;
                std::memcpy(&a, v, sizeof a);
                add(a.num);
                if (!a.data || a.num <= 0) break;
                if (p->pk == PropKind::Str) bytes(a.data, a.num);
                else if (auto* inner = prop_inner(p))
                    for (int j = 0; j < a.num; ++j)
                        value(inner, static_cast<const uint8_t*>(a.data) + size_t(j) * prop_element_stride(inner));
                break;
            }
            default: bytes(v, step);
            }
        }
    }
    void props(const Struct* s, const uint8_t* v) {
        if (s && v) for (auto* p : s->all_props) value(p, v + p->offset);
    }
    void object(Object* o) {
        obj(o);
        if (!o) return;
        add(o->id); add(o->kind == ObjKind::Object); add(o->export_index); add(name_key(o->name));
        obj(o->outer); obj(o->cls); obj(o->archetype); add(o->flags); add(o->props_size);
        props(o->cls, o->props);
        for (auto* f = o->state; f; f = f->next_owner) {
            obj(f->state); obj(f->node); add(f->code_offset); add(f->epoch); add(f->latent_id);
            add(f->enabled_lifecycle_probes); add(f->disabled_lifecycle_probes);
            for (auto& saved : f->stack) { obj(saved.state); obj(saved.node); }
        }
        if (!o->is_field()) return;
        obj(static_cast<Field*>(o)->next);
        if (o->kind == ObjKind::Property) {
            auto* p = static_cast<Property*>(o);
            obj(p->ref); obj(p->ref2); add(p->offset); add(p->elem_size);
        } else if (o->kind != ObjKind::Enum && o->kind != ObjKind::Const) {
            auto* s = static_cast<Struct*>(o);
            obj(s->super); obj(s->children); bytes(s->script.data(), s->script.size());
            for (auto* p : s->all_props) obj(p);
            if (o->kind == ObjKind::ScriptStruct) {
                auto& d = static_cast<ScriptStruct*>(s)->defaults;
                if (!d.empty()) props(s, d.data());
            }
            if (o->kind == ObjKind::Class) obj(static_cast<Class*>(o)->cdo);
        }
    }
};
inline void checkpoint(sp01::Session& s) {
    auto& w = s.scene.world;
    auto& l = w.linker();
    Graph g;
    uint64_t index = 0;
    for (auto* o : l.objects()) g.ids.emplace(o, ++index);
    for (auto& o : w.vm().created_) g.ids.emplace(o.get(), ++index);
    for (auto* o : l.objects()) g.object(o);
    for (auto& o : w.vm().created_) g.object(o.get());
    for (const auto& link : l.links_) {
        for (auto* o : link.exports) g.obj(o);
        for (auto* o : link.imports) g.obj(o);
    }
    for (auto id : l.free_object_ids_) g.add(id);
    auto graph = g.hash;
    g.hash = 13;
    for (auto* actor : w.actors()) g.obj(actor);
    for (auto& e : s.changes) {
        g.add(e.frame); g.bytes(e.package.data(), e.package.size());
        g.add(e.loaded); g.add(e.visible); g.add(e.actors);
    }
    for (auto a : s.actions) { g.add(a.first); g.add(a.second); }
    // Frame, slots, VM creations, actors, dispatch count and the three digests.
    std::printf("identity %d %zu %zu %zu %zu %016llx %016llx %016llx\n", s.changes.back().frame,
        l.objects().size(), w.vm().created_.size(), w.actors().size(), count,
        (unsigned long long)calls.hash, (unsigned long long)graph, (unsigned long long)g.hash);
    std::fflush(stdout);
}
}  // namespace amr::verify
