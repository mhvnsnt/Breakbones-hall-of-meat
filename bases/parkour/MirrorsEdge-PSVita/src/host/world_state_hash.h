// Opt-in host parity witness. Serialize values, never addresses/capacity/padding.
#pragma once
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>
#include "core/cache_hash.h"
#include "core/me_menus.h"
#include "core/names.h"
#include "core/package.h"
#include "core/particle_life.h"
#include "core/world.h"
namespace amr {
struct WorldStateHash {
    CacheHash hash;
    template<class T> void scalar(T v) { hash.update(&v, sizeof v); }
    // The linker numbers what came from a package. What the game made (guards, controllers, weapons) stands only in the
    // list of the VM, with id 0: its number is its place there. Anything else is known by its path.
    std::unordered_map<const Object*, uint64_t> numbers;
    size_t made = 0, by_path = 0;
    void object(const Object* o) {
        if (!o) return scalar(uint64_t(0));
        if (o->id) return scalar(uint64_t(o->id) + 1);
        const auto [known, added] = numbers.try_emplace(o, 0);
        if (added) {
            CacheHash path;
            const auto text = o->path();
            path.update(text.data(), text.size());
            known->second = path.digest() | uint64_t(1) << 63;
            ++by_path;
        }
        scalar(known->second);
    }
    // A name counts by its text. Its number in the table depends on which reader thread came first.
    std::vector<uint64_t> texts;
    void name(Name n) {
        if (n.index >= texts.size()) texts.resize(size_t(n.index) + 1);
        uint64_t& known = texts[n.index];
        if (!known) {
            CacheHash low;
            for (char c : names().text(n.index)) {
                if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
                low.update(&c, 1);
            }
            known = low.digest() | 1;
        }
        scalar(known); scalar(n.number);
    }
    void value(const Property* p, const uint8_t* bytes) {
        const int stride = prop_element_stride(p);
        for (int i = 0; i < p->array_dim; ++i) element(p, bytes + i * stride);
    }
    void element(const Property* p, const uint8_t* bytes) {
        switch (p->pk) {
        case PropKind::Bool: scalar(uint8_t(bool_get(p, bytes))); break;
        case PropKind::Object: case PropKind::Class: case PropKind::Component: {
            Object* o; std::memcpy(&o, bytes, sizeof o); object(o); break;
        }
        case PropKind::Interface: {
            ScriptInterface v; std::memcpy(&v, bytes, sizeof v); object(v.object); break;
        }
        case PropKind::Delegate: {
            ScriptDelegate v; std::memcpy(&v, bytes, sizeof v);
            object(v.object); name(v.function); break;
        }
        case PropKind::Name: {
            Name v; std::memcpy(&v, bytes, sizeof v); name(v); break;
        }
        case PropKind::Str: {
            const auto& a = *reinterpret_cast<const ScriptArray*>(bytes);
            scalar(a.num); if (a.num > 0) hash.update(a.data, size_t(a.num)); break;
        }
        case PropKind::Array: {
            const auto& a = *reinterpret_cast<const ScriptArray*>(bytes);
            scalar(a.num); const Property* inner = prop_inner(p);
            if (inner) for (int i = 0; i < a.num; ++i)
                element(inner, static_cast<const uint8_t*>(a.data) + i * prop_element_stride(inner));
            break;
        }
        case PropKind::Struct: {
            if (const Struct* s = prop_struct_type(p))
                for (const Property* q : s->all_props) value(q, bytes + q->offset);
            break;
        }
        default: hash.update(bytes, size_t(prop_element_stride(p))); break;
        }
    }
    uint64_t world(World& w, uint64_t* before_ui = nullptr) {
        const auto& loaded = w.linker().objects();
        if (!loaded.empty() && loaded[0]) numbers[loaded[0]] = 1;
        w.vm().visit_created([&](const Object& o) { if (!o.id) numbers[&o] = (uint64_t(1) << 32) + ++made; });
        scalar(w.frame()); scalar(w.time());
        for (Object* a : w.actors()) object(a); // actor order is observable
        // Attribution witness (AMR_STATE_HASH_SKIP_PARTICLES=1): leave out
        // particle components and the lifecycle record, so the remaining
        // differences against particle_life 0 come from finish callbacks.
        static const bool skip_particles = std::getenv("AMR_STATE_HASH_SKIP_PARTICLES") != nullptr;
        const Class* psc = skip_particles ? w.linker().find_class("Engine.ParticleSystemComponent") : nullptr;
        // AMR_STATE_HASH_SKIP_SCENES=1 leaves out what may be on the shelf (ui/shelf.h): the scenes of the packages with
        // all they hold, and the skins and fonts of the menus.
        static const bool skip_scenes = std::getenv("AMR_STATE_HASH_SKIP_SCENES") != nullptr;
        const Class* scenes = skip_scenes ? w.linker().find_class("Engine.UIScene") : nullptr;
        std::unordered_map<const Package*, bool> skins;
        const auto shelved = [&](const Object* o) {
            if (!scenes || !o->package) return false;
            const auto [it, fresh] = skins.try_emplace(o->package, false);
            if (fresh) it->second = me_menu_package(o->package->name());
            if (it->second) return true;
            for (const Object* outer = o; outer; outer = outer->outer)
                if (outer->is_a(scenes)) return true;
            return false;
        };
        const auto whole = [&](const Object* o) {
            if (!o || !o->props || !o->cls || shelved(o)) return;
            if (psc && o->is_a(psc)) return;
            object(o); object(o->cls); object(o->outer); object(o->archetype);
            // A node of a tree reads its aim poses in the template (World::aim_poses). They count as if it held them,
            // so the sum is the one of a game with aim_copies.
            const auto* poses = w.aim_poses(o->cls);
            const Object* source = poses ? w.get_object(const_cast<Object*>(o), names().str(poses->source->name).c_str()) : nullptr;
            for (Property* p : o->cls->all_props) {
                object(p);
                if (source && p == poses->source) object(nullptr);
                else value(p, (source && p == poses->profiles ? source : o)->props + p->offset);
            }
            const StateFrame* state = w.vm().current_state_frame(o);
            scalar(uint8_t(state != nullptr));
            if (state) {
                object(state->state); object(state->node);
                scalar(state->code_offset); scalar(state->epoch);
                scalar(uint8_t(bool(state->latent))); scalar(state->latent_id);
                for (const Object* used : state->latent_objects) object(used);
                scalar(state->enabled_lifecycle_probes); scalar(state->disabled_lifecycle_probes);
                scalar(uint32_t(state->stack.size()));
                for (const auto& entry : state->stack) {
                    object(entry.state); object(entry.node); scalar(entry.code_offset);
                }
            }
        };
        for (const Object* o : loaded) whole(o);
        scalar(uint64_t(made));
        w.vm().visit_created([&](const Object& o) { if (!o.id) { name(o.name); whole(&o); } });
        // Lifecycle state outside object properties (instances, clocks,
        // logical particles, pool order). Absent with particle_life 0.
        if (const ParticleLife* life = w.particle_life(); life && !skip_particles) life->hash(hash);
        if (before_ui) *before_ui = hash.digest();
        const auto& ui = w.ui().runtime();
        if (ui.event_count()) {
            scalar(ui.event_count());
            scalar(ui.event_digest());
        }
        return hash.digest();
    }
};
} // namespace amr
