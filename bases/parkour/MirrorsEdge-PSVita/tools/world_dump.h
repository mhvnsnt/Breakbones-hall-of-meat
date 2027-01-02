// ME_ROUTE_DUMP=TICK,TICK writes the whole world after these ticks to TABLE.TICK.dump: the order of the actors, every
// property of every object and its state code. An object is named by its address: tools/world_pairs.py pairs two of
// these files, so runs that make their objects in another order can be compared too.
// Not in it: what C++ keeps outside the properties, such as particle clocks and collision indices.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "../src/core/linker.h"
#include "../src/core/names.h"
#include "../src/core/props.h"
#include "../src/core/vm.h"
#include "../src/core/world.h"

namespace amr {
class WorldDump {
public:
    static void after(World& w, const std::string& table, int frame) {
        static const char* ticks = std::getenv("ME_ROUTE_DUMP");
        if (!ticks) return;
        if (("," + std::string(ticks) + ",").find("," + std::to_string(frame) + ",") == std::string::npos) return;
        WorldDump(table + "." + std::to_string(frame) + ".dump").write(w);
    }

private:
    explicit WorldDump(const std::string& path) : out_(std::fopen(path.c_str(), "w"), std::fclose) {
        if (!out_) throw std::runtime_error("cannot write " + path);
    }
    template <class... Args>
    void text(const char* format, Args... args) { std::fprintf(out_.get(), format, args...); }
    void text(const char* plain) { std::fputs(plain, out_.get()); }

    // Classes and functions have no values: they are named by their path.
    void object(const Object* o) {
        if (!o) text("none ");
        else if (o->props) text("#%p ", static_cast<const void*>(o));
        else text("'%s ", o->path().c_str());
    }
    template <class T>
    static T read(const uint8_t* data) {
        T value;
        std::memcpy(&value, data, sizeof value);
        return value;
    }
    void value(const Property* p, const uint8_t* data) {
        for (int i = 0; i < p->array_dim; ++i) element(p, data + i * prop_element_stride(p));
    }
    void element(const Property* p, const uint8_t* data) {
        switch (p->pk) {
        case PropKind::Bool: text("%d ", int(bool_get(p, data))); break;
        case PropKind::Byte: text("%d ", int(*data)); break;
        case PropKind::Int: text("%d ", int(read<int32_t>(data))); break;
        case PropKind::Float: text("%.9g ", double(read<float>(data))); break;
        case PropKind::Name: text("'%s ", names().str(read<Name>(data)).c_str()); break;
        case PropKind::Object: case PropKind::Class: case PropKind::Component: object(read<Object*>(data)); break;
        case PropKind::Interface: object(read<ScriptInterface>(data).object); break;
        case PropKind::Delegate: {
            const auto delegate = read<ScriptDelegate>(data);
            object(delegate.object);
            text("'%s ", names().str(delegate.function).c_str());
            break;
        }
        case PropKind::Str: {
            const auto& list = *reinterpret_cast<const ScriptArray*>(data);
            text("\"");
            for (int i = 0; i < list.num; ++i) {
                const char c = static_cast<const char*>(list.data)[i];
                std::fputc(c >= ' ' && c != '"' ? c : '_', out_.get());
            }
            text("\" ");
            break;
        }
        case PropKind::Struct:
            if (const auto* s = prop_struct_type(p)) for (const auto* q : s->all_props) value(q, data + q->offset);
            break;
        case PropKind::Array: {
            const auto& list = *reinterpret_cast<const ScriptArray*>(data);
            const auto* inner = prop_inner(p);
            text("[%d ", list.num);
            for (int i = 0; inner && i < list.num; ++i)
                element(inner, static_cast<const uint8_t*>(list.data) + i * prop_element_stride(inner));
            text("] ");
            break;
        }
        default: text("? "); break;
        }
    }
    void write(World& w) {
        text("ACTORS ");
        for (const auto* actor : w.actors()) object(actor);
        text("\n");
        // The linker lists what was loaded. What the game made, the guards for
        // example, is only in the list of the VM.
        std::vector<const Object*> all(w.linker().objects().begin(), w.linker().objects().end());
        const_cast<Vm&>(w.vm()).for_each_created([&](Object& o) { all.push_back(&o); });
        for (const auto* o : all) {
            if (!o || !o->props || !o->cls) continue;
            text("O #%p %s %s %s\n", static_cast<const void*>(o), o->id ? "loaded" : "made", o->cls->path().c_str(),
                 o->path().c_str());
            text("(outer) "), object(o->outer), text("\n(archetype) "), object(o->archetype), text("\n");
            for (const auto* p : o->cls->all_props) {
                text("%s ", names().str(p->name).c_str());
                value(p, o->props + p->offset);
                text("\n");
            }
            const auto* state = w.vm().current_state_frame(o);
            if (!state) continue;
            text("(state) "), object(state->state), object(state->node);
            text("%d %d ", int(state->code_offset), int(bool(state->latent)));
            for (const auto& below : state->stack) object(below.state), object(below.node), text("%d ", int(below.code_offset));
            text("\n");
        }
    }
    std::unique_ptr<FILE, int (*)(FILE*)> out_;
};
}  // namespace amr
