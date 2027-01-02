#include "script_profile.h"

#ifndef __vita__
#include "linker.h"
#include "vm.h"
#include "world.h"

#include <map>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace amr::script_profile {

struct CodeRow {
    unsigned id = 0;
    uint64_t calls = 0;
    uint64_t tick_calls = 0;
    uint64_t inclusive_ns = 0;
    perf::ExclusiveRow dispatch;
};

struct RootRow {
    uint64_t calls = 0;
    perf::ExclusiveRow dispatch;
};

using RootKey = std::tuple<unsigned, unsigned, unsigned, Phase, unsigned, unsigned, float>;
using EdgeKey = std::pair<unsigned, unsigned>;

struct Capture {
    std::FILE* out = nullptr;
    int frame = 0;
    int ticks = 0;
    unsigned next_id = 1;
    uint64_t generation = 0;
    std::unordered_map<const Object*, CodeRow*> cache;
    std::map<std::string, CodeRow> symbols;
    CodeRow no_symbol;
    std::map<RootKey, RootRow> roots;
    std::map<EdgeKey, uint64_t> script_edges;
    std::vector<CodeRow*> called_this_tick;
    std::unordered_map<uint64_t, perf::ExclusiveRow> native_edges;

    CodeRow& symbol(const Object* obj) {
        if (!obj) return no_symbol;
        const uint64_t current = linker_generation();
        if (generation != current) { cache.clear(); generation = current; }
        auto it = cache.find(obj);
        if (it != cache.end()) return *it->second;
        auto& row = symbol_path(obj->path());
        cache.emplace(obj, &row);
        return row;
    }

    CodeRow& symbol_path(const std::string& path) {
        auto& row = symbols[path];
        if (!row.id) {
            row.id = next_id++;
            std::fprintf(out, "symbol\t%u\t%s\n", row.id, path.c_str());
        }
        return row;
    }
};

thread_local Capture* capture = nullptr;
thread_local Capture* active = nullptr;
thread_local const Origin* origin = nullptr;
thread_local Invocation* invocation = nullptr;

static uint64_t now_ns() {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

Session::Session(std::FILE* out) {
    if (!out) return;
    capture = new Capture;
    capture->out = out;
    std::fputs(
        "# ticks: count\n"
        "# symbol: id path\n"
        "# code: id calls inclusive_ns body_scopes exclusive_vm_ns\n"
        "# code_tick: frame id calls\n"
        "# edge: caller callee calls\n"
        "# native: caller callee calls exclusive_native_ns\n"
        "# root: frame code receiver class phase owner flags tickgroup rate calls body_scopes exclusive_vm_ns\n"
        "# phase: 0 event, 1 streaming, 2 tick, 3 state, 4 timer, 5 player, 6 animtree, 7 kismet\n"
        "# owner flags: 1 static, 2 no-delete, 4 tick-disabled, 8 hidden; 0 symbol means absent\n", out);
}

Session::~Session() {
    delete capture;
    capture = nullptr;
}

bool Session::finish() {
    if (!capture) return true;
    auto& p = *capture;
    std::fprintf(p.out, "ticks\t%d\n", p.ticks);
    for (const auto& [path, row] : p.symbols)
        if (row.calls || row.dispatch.calls)
            std::fprintf(p.out, "code\t%u\t%llu\t%llu\t%llu\t%llu\n", row.id,
                         static_cast<unsigned long long>(row.calls),
                         static_cast<unsigned long long>(row.inclusive_ns),
                         static_cast<unsigned long long>(row.dispatch.calls),
                         static_cast<unsigned long long>(row.dispatch.ns));
    for (const auto& [key, calls] : p.script_edges)
        std::fprintf(p.out, "edge\t%u\t%u\t%llu\n", key.first, key.second,
                     static_cast<unsigned long long>(calls));
    for (const auto& [key, row] : p.native_edges)
        std::fprintf(p.out, "native\t%u\t%u\t%llu\t%llu\n", unsigned(key >> 32), unsigned(key),
                     static_cast<unsigned long long>(row.calls),
                     static_cast<unsigned long long>(row.ns));
    return std::fflush(p.out) == 0 && !std::ferror(p.out);
}

Tick::Tick(int frame) {
    if (!capture) return;
    active = capture;
    active->frame = frame;
    ++active->ticks;
}

Tick::~Tick() {
    if (!active) return;
    for (const auto& [key, row] : active->roots) {
        const auto [code, receiver, cls, phase, owner, flags_group, rate] = key;
        std::fprintf(active->out, "root\t%d\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%.9g\t%llu\t%llu\t%llu\n",
                     active->frame, code, receiver, cls, unsigned(phase), owner, flags_group >> 8,
                     flags_group & 255, double(rate), static_cast<unsigned long long>(row.calls),
                     static_cast<unsigned long long>(row.dispatch.calls),
                     static_cast<unsigned long long>(row.dispatch.ns));
    }
    active->roots.clear();
    for (CodeRow* row : active->called_this_tick) {
        std::fprintf(active->out, "code_tick\t%d\t%u\t%llu\n", active->frame, row->id,
                     static_cast<unsigned long long>(row->tick_calls));
        row->tick_calls = 0;
    }
    active->called_this_tick.clear();
    active = nullptr;
}

void Invocation::begin(const Object* fn, const Object* self, const Object* caller, Kind kind) {
    node = fn;
    code = &active->symbol(fn);
    parent = invocation;
    invocation = this;
    if (parent) {
        root = parent->root;
    } else {
        const Phase phase = origin ? origin->phase : Phase::Event;
        Object* owner = origin ? origin->actor : nullptr;
        unsigned flags_group = 0;
        if (owner) {
            auto& w = *origin->world;
            unsigned flags = unsigned(w.get_bool(owner, "bStatic")) |
                             (unsigned(w.get_bool(owner, "bNoDelete")) << 1) |
                             (unsigned(w.get_bool(owner, "bTickIsDisabled")) << 2) |
                             (unsigned(w.get_bool(owner, "bHidden")) << 3);
            flags_group = (flags << 8) | w.get_byte(owner, "TickGroup");
        }
        const unsigned receiver = active->symbol(self).id;
        const unsigned cls = active->symbol(self ? self->cls : nullptr).id;
        const unsigned owner_id = active->symbol(owner).id;
        const float rate = origin ? origin->rate : 0;
        root = &active->roots[{code->id, receiver, cls, phase, owner_id, flags_group, rate}];
        ++root->calls;
    }
    if (kind == Kind::Script) {
        const unsigned caller_id = caller ? active->symbol(caller).id : parent ? parent->code->id : 0;
        ++active->script_edges[{caller_id, code->id}];
        ++code->calls;
        if (++code->tick_calls == 1) active->called_this_tick.push_back(code);
        start = now_ns();
    }
}

void Invocation::end() {
    if (start) code->inclusive_ns += now_ns() - start;
    invocation = parent;
}

perf::ExclusiveRow* Invocation::dispatch_row(const Object* executing_node) const {
    return node == executing_node ? &code->dispatch : &active->symbol(executing_node).dispatch;
}

perf::ExclusiveRow* Invocation::root_row() const { return &root->dispatch; }

perf::ExclusiveRow* dispatch_row(const Object* executing_node) {
    return invocation ? invocation->dispatch_row(executing_node)
                      : &active->symbol(executing_node).dispatch;
}

perf::ExclusiveRow* native_row(const Object* fn, const Frame& frame) {
    // A native ProcessEvent frame names the callee itself. In that case the
    // running invocation is the caller (or the host when the stack is empty).
    const unsigned caller = frame.node && frame.node != fn ? active->symbol(frame.node).id :
                            invocation ? invocation->code->id : 0;
    const uint64_t key = (uint64_t(caller) << 32) | active->symbol(fn).id;
    return &active->native_edges[key];
}

}  // namespace amr::script_profile
#endif
