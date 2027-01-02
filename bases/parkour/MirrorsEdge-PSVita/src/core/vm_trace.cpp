// Host only: a digest of what every script call did, for tools/vm_compare.py.
#include "vm.h"

#ifndef ME_VITA

#include <cstdio>
#include <cstdlib>

#include "vm_inline.h"

namespace amr {
namespace {

struct Digest {
    uint64_t v = 14695981039346656037ull;
    bool show = false;  // print the value after each part
    void part(const Property* p) const {
        if (show) std::fprintf(stderr, "  %016llx %s\n", (unsigned long long)v, p->path().c_str());
    }
    void word(uint64_t x) {
        v = (v ^ x) * 0x9e3779b97f4a7c15ull;
        v ^= v >> 29;
    }
    void bytes(const uint8_t* p, size_t n) {
        for (; n >= 8; p += 8, n -= 8) { uint64_t x; std::memcpy(&x, p, 8); word(x); }
        uint64_t x = 0;
        std::memcpy(&x, p, n);
        if (n) word(x);
    }
    // Addresses differ between two processes: name an object instead.
    void object(const Object* o) {
        if (!o) return word(0);
        if (o->id) return word(o->id);
        word(name_key(o->name));
        word(o->cls ? o->cls->id : 1);
    }
    void element(const Property* p, const uint8_t* at) {
        switch (p->pk) {
        case PropKind::Bool: word(bool_get(p, at)); break;
        case PropKind::Object:
        case PropKind::Class:
        case PropKind::Component: {
            const Object* o;
            std::memcpy(&o, at, sizeof o);
            object(o);
            break;
        }
        case PropKind::Delegate:
        case PropKind::Interface: {
            const Object* o;
            std::memcpy(&o, at, sizeof o);
            object(o);
            if (p->pk == PropKind::Delegate) {
                ScriptDelegate d;
                std::memcpy(&d, at, sizeof d);
                word(name_key(d.function));
            }
            break;
        }
        case PropKind::Str: {
            ScriptArray a;
            std::memcpy(&a, at, sizeof a);
            word(uint64_t(a.num));
            if (a.data && a.num > 0) bytes(static_cast<const uint8_t*>(a.data), size_t(a.num));
            break;
        }
        case PropKind::Array: {
            ScriptArray a;
            std::memcpy(&a, at, sizeof a);
            word(uint64_t(a.num));
            if (const auto* inner = prop_inner(p))
                for (int32_t i = 0; i < a.num; ++i)
                    element(inner, static_cast<const uint8_t*>(a.data) + i * inner->elem_size);
            break;
        }
        case PropKind::Struct:
            if (const auto* type = prop_struct_type(p)) fields(type->all_props, at);
            break;
        case PropKind::Map: break;
        default: bytes(at, size_t(p->elem_size));
        }
    }
    void property(const Property* p, const uint8_t* at) {
        for (int32_t i = 0; i < std::max(p->array_dim, 1); ++i) element(p, at + i * p->elem_size);
    }
    void fields(const std::vector<Property*>& properties, const uint8_t* base) {
        for (const auto* p : properties) property(p, base + p->offset);
    }
    void state_of(const Object* o) {
        if (!o || !o->cls || !o->props) return;
        for (const auto* p : o->cls->all_props) {
            property(p, o->props + p->offset);
            part(p);
        }
    }
};

}  // namespace

struct VmTrace {
    struct Row {
        uint64_t digest, steps;
        uint32_t calls, natives, function, object;
    };
    std::FILE* out;
    uint64_t rows = 0;
    size_t world_every;
    uint64_t shown;  // row whose parts go to stderr
};

void Vm::open_trace() {
    const char* path = std::getenv("ME_VM_TRACE");
    if (!path) return;
    std::FILE* out = std::fopen(path, "wb");
    if (!out) fail(nullptr, std::string("cannot open ") + path);
    std::setvbuf(out, nullptr, _IOFBF, 1 << 20);
    const char* every = std::getenv("ME_VM_TRACE_WORLD");
    trace_ = new VmTrace{out, 0, every ? size_t(std::atoll(every)) : 100000, 0};
    if (const char* row = std::getenv("ME_VM_TRACE_SHOW")) trace_->shown = std::strtoull(row, nullptr, 0);
}

void Vm::close_trace() {
    if (!trace_) return;
    std::fclose(trace_->out);
    delete trace_;
    trace_ = nullptr;
}

void Vm::trace_call(const Function* fn, const Object* self, const uint8_t* locals, const uint8_t* result) {
    Digest d;
    fold_steps();
    d.show = ++trace_->rows == trace_->shown;
    if (d.show) std::fprintf(stderr, "vm trace: %s on %s\n", fn->path().c_str(), self ? self->path().c_str() : "None");
    if (result && fn->return_prop) d.property(fn->return_prop, result);
    if (d.show && fn->return_prop) d.part(fn->return_prop);
    if (locals)
        for (const auto* p : fn->own_props)
            if (!(p->prop_flags & CPF_ReturnParm)) {
                d.property(p, locals + p->offset);
                d.part(p);
            }
    d.state_of(self);
    // The last lvalue outlives the call.
    d.word(prop ? prop->id : 0);
    if (d.show) std::fprintf(stderr, "  lvalue %s of %s, optional %d, log %u\n", prop ? prop->path().c_str() : "None",
                             prop_object ? prop_object->path().c_str() : "None", skipped_optional_, unsigned(log_.size()));
    d.object(prop_object);
    // An element of a dynamic array keeps its owner, with an address of the heap.
    if (prop_object && prop_object->props) {
        const auto offset = uintptr_t(prop_addr) - uintptr_t(prop_object->props);
        d.word(offset < size_t(std::max(prop_object->props_size, 0)) ? offset : ~0ull);
    }
    d.word(skipped_optional_);
    d.word(log_.size());
    if (!log_.empty())
        d.bytes(reinterpret_cast<const uint8_t*>(log_.back().data()), log_.back().size());
    // Now and then, everything that exists.
    if (trace_->rows % trace_->world_every == 0) {
        for (const Object* o : lk_.objects()) d.state_of(o);
        for (const auto& o : created_) d.state_of(o.get());
    }
    const VmTrace::Row row{d.v, stats_.steps, uint32_t(stats_.calls), uint32_t(stats_.native_calls), fn->id,
                           self ? (self->id ? self->id : self->name.index) : 0};
    std::fwrite(&row, sizeof row, 1, trace_->out);
}

}  // namespace amr
#endif
