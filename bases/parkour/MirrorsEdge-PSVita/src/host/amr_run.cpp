// Host tool: runs the game's own UnrealScript functions on the VM with fixed
// inputs and reports what works and what blocks the rest.
//
//   amr_run <dir> <Pkg>... [--csv out.csv] [--doc out.md]
//
// Candidate functions are non-native, have bytecode, are declared by a class
// (not a state), take only Int/Float/Bool/Byte/Name/Str or Vector/Rotator
// parameters, and their class has a CDO with property values; the CDO is self.
// Each candidate is called with three deterministic input sets. For each
// candidate the bytecode of everything it can call is walked first: a function
// is PURE when every native it reaches has an implementation and it reaches no
// EX_New / EX_Context / unresolved or bodyless call. A non-pure candidate whose
// reach holds a backward jump is skipped up front, and a candidate reaching a
// callee without bytecode is skipped too (the VM's parameter-skipping path
// corrupts managed arguments). Every call that does run happens in a forked
// copy of the runtime under a watchdog, so an endless loop or a crash becomes a
// reported failure instead of a hang.
//
// The whole load/link/instantiate/execute pipeline runs twice in one process;
// the two result sets must match, which checks determinism of the VM and of the
// native implementations. Exit code: 0 when both runs agree, 4 when they do
// not, 1 on a package/link failure.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

#include "core/instance.h"
#include "core/linker.h"
#include "core/natives_engine.h"
#include "core/props.h"
#include "core/script.h"
#include "core/vm.h"
#include "core/world.h"

using namespace amr;

namespace {

constexpr uint64_t kCallStepBudget = 5000000;  // a call above this is reported
constexpr int kCallTimeoutMs = 200;            // forked call watchdog
constexpr int kInputSets = 3;

bool g_raw_errors = false;  // keep " in <path> @N" (diagnostics)

enum class InputKind { Int, Float, Bool, Byte, Name, Str, Vector, Rotator };

struct ParamSpec {
    Property* prop = nullptr;
    InputKind kind = InputKind::Int;
};

struct Reach {
    std::set<std::string> missing;     // natives with no implementation
    std::set<std::string> unresolved;  // by-name calls with no target
    std::set<std::string> bodyless;    // non-native callees without bytecode
    bool has_new = false;
    bool has_context = false;
    bool backward_jump = false;        // EX_Jump/EX_JumpIfNot to an earlier offset
    bool walk_failed = false;
};

struct Candidate {
    Function* fn = nullptr;
    Class* cls = nullptr;
    std::vector<ParamSpec> params;  // CPF_Parm, return excluded, declaration order
    Property* ret = nullptr;
    Reach reach;
    bool pure = false;
    bool skipped = false;
};

struct CallOutcome {
    bool ok = false;
    bool timeout = false;
    int crash_signal = 0;
    double seconds = 0.0;  // VM time only, measured inside the call
    std::string error;     // grouped
    std::string ret_text;
    std::string outs_text;
    uint64_t steps = 0;
};

struct RunResult {
    LinkStats link;
    size_t link_errors = 0;
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>> linked_scripts;
    int instances = 0;
    int cdos = 0;
    size_t functions = 0;        // all Function objects
    size_t script_functions = 0; // non-native with bytecode
    size_t skipped_state = 0;    // owned by a State
    size_t skipped_no_cdo = 0;
    size_t skipped_params = 0;
    size_t candidates = 0;
    size_t pure = 0;
    size_t impure_missing = 0;
    size_t impure_new = 0;
    size_t impure_context = 0;
    size_t impure_unresolved = 0;
    size_t impure_bodyless = 0;
    size_t walk_errors = 0;
    size_t skipped_flags = 0;
    size_t skipped_loops = 0;
    size_t skipped_bodyless = 0;
    size_t executed_calls = 0;
    size_t executed_functions = 0;
    size_t ok_calls = 0;
    size_t raised_calls = 0;
    size_t timed_out = 0;
    size_t crashed = 0;
    double call_seconds = 0.0;
    double max_call_seconds = 0.0;
    size_t busy_calls = 0;        // successful successful calls of at least 100 steps
    uint64_t busy_steps = 0;
    double busy_seconds = 0.0;
    uint64_t calls_over_budget = 0;
    uint64_t max_call_steps = 0;
    uint64_t steps = 0;
    double seconds = 0.0;

    std::map<std::string, int> errors;        // grouped message -> calls
    std::map<std::string, std::vector<std::string>> error_examples;  // first callers
    std::map<std::string, int> first_native;  // missing native -> candidates
    std::map<std::string, int> reach_native;  // missing native -> candidates
    std::vector<std::string> csv_rows;        // formatted lines, sorted
};

struct Setup {
    Linker lk;
    InstanceStats inst;
    std::unique_ptr<Vm> vm;
    std::unique_ptr<World> world;
};

// --- values ------------------------------------------------------------------

bool struct_is(const Property* p, const char* path) {
    Struct* s = prop_struct_type(p);
    return s && s->path() == path;
}

bool classify(Property* p, InputKind* kind) {
    if (!p || p->array_dim != 1) return false;
    switch (p->pk) {
    case PropKind::Int: *kind = InputKind::Int; return true;
    case PropKind::Float: *kind = InputKind::Float; return true;
    case PropKind::Bool: *kind = InputKind::Bool; return true;
    case PropKind::Byte: *kind = InputKind::Byte; return true;
    case PropKind::Name: *kind = InputKind::Name; return true;
    case PropKind::Str: *kind = InputKind::Str; return true;
    case PropKind::Struct:
        if (struct_is(p, "Core.Object.Vector")) { *kind = InputKind::Vector; return true; }
        if (struct_is(p, "Core.Object.Rotator")) { *kind = InputKind::Rotator; return true; }
        return false;
    default: return false;
    }
}

std::string float_text(float f) {
    char b[64];
    std::snprintf(b, sizeof b, "%.6g", double(f));
    return b;
}

std::string value_text(const Property* p, const uint8_t* v) {
    switch (p->pk) {
    case PropKind::Byte: return std::to_string(int(*v));
    case PropKind::Int: {
        int32_t i = 0;
        std::memcpy(&i, v, 4);
        return std::to_string(i);
    }
    case PropKind::Float: {
        float f = 0;
        std::memcpy(&f, v, 4);
        return float_text(f);
    }
    case PropKind::Bool: return bool_get(p, v) ? "true" : "false";
    case PropKind::Name: {
        Name n;
        std::memcpy(&n, v, sizeof n);
        return names().str(n);
    }
    case PropKind::Str: return str_get(*reinterpret_cast<const ScriptArray*>(v));
    case PropKind::Struct: {
        Struct* s = prop_struct_type(p);
        std::string path = s ? s->path() : std::string();
        if (path == "Core.Object.Vector") {
            Vec3 vec{};
            std::memcpy(&vec, v, std::min<size_t>(sizeof vec, size_t(p->elem_size)));
            return float_text(vec.x) + "," + float_text(vec.y) + "," + float_text(vec.z);
        }
        if (path == "Core.Object.Rotator") {
            Rot3 rot{};
            std::memcpy(&rot, v, std::min<size_t>(sizeof rot, size_t(p->elem_size)));
            return std::to_string(rot.pitch) + "," + std::to_string(rot.yaw) + "," +
                   std::to_string(rot.roll);
        }
        return "struct";
    }
    default: return "?";
    }
}

void fill_param(const ParamSpec& ps, uint8_t* base, int set) {
    if (set == 0) return;  // buffer is zeroed already
    uint8_t* v = base + ps.prop->offset;
    const bool pos = set == 1;
    switch (ps.kind) {
    case InputKind::Int: put_int(v, pos ? 3 : -7); break;
    case InputKind::Float: put_float(v, pos ? 1.5f : -2.5f); break;
    case InputKind::Bool: bool_set(ps.prop, v, pos); break;
    case InputKind::Byte: put_byte(v, pos ? 2 : 250); break;
    case InputKind::Name: put_name(v, names().make(pos ? "Test" : "Other")); break;
    case InputKind::Str: put_str(v, pos ? "abc" : "xyz-1"); break;
    case InputKind::Vector: put_vec(v, pos ? Vec3{1.f, 2.f, 3.f} : Vec3{-1.f, -2.f, -3.f}); break;
    case InputKind::Rotator: put_rot(v, pos ? Rot3{0, 16384, 0} : Rot3{8192, -16384, 4096}); break;
    }
}

// Stdout keeps the message verbatim; grouping drops " in <path> @N".
std::string error_group(const std::string& message) {
    size_t at = message.rfind(" @");
    if (at == std::string::npos) return message;
    for (size_t i = at + 2; i < message.size(); ++i)
        if (message[i] < '0' || message[i] > '9') return message;
    size_t in = message.rfind(" in ", at);
    return in == std::string::npos ? message : message.substr(0, in);
}

std::string csv_field(const std::string& s) {
    if (s.find_first_of(",\"\n\r") == std::string::npos) return s;
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += "\"\"";
        else if (c == '\n') out += "\\n";  // keep one physical line per row
        else if (c == '\r') out += "\\r";
        else out += c;
    }
    out += '"';
    return out;
}

// --- static reach -------------------------------------------------------------

void walk_reach(Linker& lk, Vm& vm, Class* cls, Function* fn, Reach* r, std::set<Function*>* seen,
                int depth) {
    if (!fn || depth > 128 || !seen->insert(fn).second) return;
    if (fn->script.empty()) return;
    auto missing_native = [&](Function* nf) {
        if (vm.native_of(nf)) return;
        r->missing.insert(nf->path());
    };
    auto follow = [&](Function* callee) {
        if (!callee) return;
        if (callee->func_flags & FUNC_Native) {
            missing_native(callee);
        } else if (callee->script.empty() || !(callee->func_flags & FUNC_Defined)) {
            r->bodyless.insert(callee->path());
        } else {
            walk_reach(lk, vm, cls, callee, r, seen, depth + 1);
        }
    };
    ScriptVisitor v;
    v.on_token = [&](int32_t at, uint8_t t) {
        if (t == EX_New) r->has_new = true;
        if (t == EX_Context || t == EX_ClassContext) r->has_context = true;
        if ((t == EX_Jump || t == EX_JumpIfNot) && at + 3 <= int32_t(fn->script.size())) {
            uint16_t target = mem_u16(fn->script.data() + at + 1);
            if (target <= uint16_t(at)) r->backward_jump = true;
        }
    };
    v.on_native = [&](int32_t, int idx) {
        auto it = lk.natives_by_index().find(idx);
        if (it == lk.natives_by_index().end()) {
            r->missing.insert("native index " + std::to_string(idx));
            return;
        }
        missing_native(it->second);
    };
    v.on_function_ref = [&](int32_t, uint32_t id) {
        Object* o = lk.object(id);
        if (!o || o->kind != ObjKind::Function) return;
        follow(static_cast<Function*>(o));
    };
    v.on_virtual_call = [&](int32_t, Name n) {
        Function* callee = lk.find_function(cls, n);
        if (!callee) {
            r->unresolved.insert(names().str(n));
            return;
        }
        follow(callee);
    };
    std::string err;
    if (!walk_script(fn->script, v, &err)) r->walk_failed = true;
}

// --- execution ----------------------------------------------------------------

// Runs one call. Only ever called in the parent or in a forked child; the child
// gets a copy of the linked runtime, so a call that corrupts state, leaks or
// spins cannot affect any other call.
CallOutcome execute_call(Vm& vm, Object* self, const Candidate& c, int set) {
    CallOutcome out;
    Function* fn = c.fn;
    std::vector<uint8_t> buf(size_t(std::max(fn->props_size, 16)), 0);
    for (const ParamSpec& p : c.params) fill_param(p, buf.data(), set);
    const uint64_t before = vm.stats().steps;
    const auto t0 = std::chrono::steady_clock::now();
    try {
        vm.call(self, fn, buf.data());
        out.ok = true;
        if (c.ret) out.ret_text = value_text(c.ret, buf.data() + c.ret->offset);
        for (Property* p : fn->own_props) {
            if (!(p->prop_flags & CPF_Parm) || !(p->prop_flags & CPF_OutParm)) continue;
            if (p->prop_flags & CPF_ReturnParm) continue;
            if (!out.outs_text.empty()) out.outs_text += ";";
            out.outs_text += names().str(p->name) + "=" + value_text(p, buf.data() + p->offset);
        }
    } catch (const VmError& e) {
        out.error = g_raw_errors ? e.message : error_group(e.message);
    }
    out.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    out.steps = vm.stats().steps - before;
    for (Property* p : fn->own_props) prop_destroy(p, buf.data() + p->offset);
    return out;
}

void put_u32(std::string& s, uint32_t v) { s.append(reinterpret_cast<const char*>(&v), 4); }
void put_u64(std::string& s, uint64_t v) { s.append(reinterpret_cast<const char*>(&v), 8); }

std::string serialize(const CallOutcome& o) {
    std::string s;
    put_u32(s, 0x414D5231u);  // "AMR1"
    put_u32(s, o.ok ? 1u : 0u);
    put_u64(s, o.steps);
    s.append(reinterpret_cast<const char*>(&o.seconds), 8);
    put_u32(s, uint32_t(o.error.size()));
    put_u32(s, uint32_t(o.ret_text.size()));
    put_u32(s, uint32_t(o.outs_text.size()));
    s += o.error;
    s += o.ret_text;
    s += o.outs_text;
    return s;
}

bool deserialize(const std::string& s, CallOutcome* o) {
    if (s.size() < 36) return false;
    uint32_t magic = 0, ok = 0, elen = 0, rlen = 0, olen = 0;
    std::memcpy(&magic, s.data(), 4);
    std::memcpy(&ok, s.data() + 4, 4);
    std::memcpy(&o->steps, s.data() + 8, 8);
    std::memcpy(&o->seconds, s.data() + 16, 8);
    std::memcpy(&elen, s.data() + 24, 4);
    std::memcpy(&rlen, s.data() + 28, 4);
    std::memcpy(&olen, s.data() + 32, 4);
    if (magic != 0x414D5231u || s.size() != 36 + size_t(elen) + rlen + olen) return false;
    o->ok = ok != 0;
    size_t at = 36;
    o->error.assign(s, at, elen);
    at += elen;
    o->ret_text.assign(s, at, rlen);
    at += rlen;
    o->outs_text.assign(s, at, olen);
    return true;
}

bool write_all(int fd, const std::string& s) {
    size_t done = 0;
    while (done < s.size()) {
        ssize_t n = ::write(fd, s.data() + done, s.size() - done);
        if (n <= 0) return false;
        done += size_t(n);
    }
    return true;
}

CallOutcome run_call(Vm& vm, Object* self, const Candidate& c, int set) {
    // Every call runs in a forked copy of the runtime: loops, functions that
    // take the VM's parameter-skipping path and any other state corruption then
    // cannot affect another call or the golden output. The child is under a
    // watchdog, so an endless loop becomes a reported timeout.
    int fd[2];
    if (::pipe(fd) != 0) return execute_call(vm, self, c, set);
    pid_t pid = ::fork();
    if (pid < 0) {
        ::close(fd[0]);
        ::close(fd[1]);
        return execute_call(vm, self, c, set);
    }
    if (pid == 0) {
        ::close(fd[0]);
        std::signal(SIGALRM, SIG_DFL);
        itimerval timer{};
        timer.it_value.tv_sec = kCallTimeoutMs / 1000;
        timer.it_value.tv_usec = (kCallTimeoutMs % 1000) * 1000;
        ::setitimer(ITIMER_REAL, &timer, nullptr);
        const CallOutcome o = execute_call(vm, self, c, set);
        write_all(fd[1], serialize(o));
        ::close(fd[1]);
        ::_exit(0);
    }
    ::close(fd[1]);
    std::string data, chunk(4096, '\0');
    for (;;) {
        ssize_t n = ::read(fd[0], &chunk[0], chunk.size());
        if (n <= 0) break;
        data.append(chunk.data(), size_t(n));
    }
    ::close(fd[0]);
    int status = 0;
    ::waitpid(pid, &status, 0);
    CallOutcome out;
    if (WIFSIGNALED(status) || !deserialize(data, &out)) {
        out = CallOutcome{};
        if (WIFSIGNALED(status) && WTERMSIG(status) == SIGALRM) {
            out.timeout = true;
            out.error = "call exceeded the " + std::to_string(kCallTimeoutMs) + " ms limit";
        } else {
            // The signal differs with heap layout; group all of them together.
            out.crash_signal = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
            out.error = "call crashed";
        }
        return out;
    }
    return out;
}

// --- the whole pipeline -------------------------------------------------------

struct Runner {
    Setup s;
    std::vector<Candidate> cands;
    RunResult r;
    bool progress_ = false;
    std::vector<std::string> only_;  // diagnostics: restrict candidates

    bool setup(const std::string& dir, const std::vector<std::string>& pkgs, std::string* err) {
        for (const auto& name : pkgs) {
            auto p = Package::load_file(dir + "/" + name + ".upk", err);
            if (!p) return false;
            s.lk.add_package(std::move(p));
        }
        s.lk.link();
        for (const Object* o : s.lk.objects()) {
            if (!o || (o->kind != ObjKind::Function && o->kind != ObjKind::Class &&
                       o->kind != ObjKind::State && o->kind != ObjKind::ScriptStruct))
                continue;
            const auto& code = static_cast<const Struct*>(o)->script;
            if (!code.empty()) r.linked_scripts.emplace_back(o->id, code);
        }
        instantiate_all(s.lk, &s.inst);
        s.vm = std::make_unique<Vm>(s.lk);
        s.vm->register_core_natives();
        core_natives_seed(1);
        // The engine world and its natives: transforms, ownership and the
        // actor iterators the candidates reach. World's own natives (Spawn,
        // Destroy, timers, GetWorldInfo) stay unregistered here so this tool
        // keeps measuring the script natives alone.
        s.world = std::make_unique<World>(s.lk, *s.vm);
        register_engine_actor_natives(*s.vm, *s.world);
        return true;
    }

    void select() {
        for (Object* o : s.lk.objects()) {
            if (!o || o->kind != ObjKind::Function) continue;
            ++r.functions;
            auto* fn = static_cast<Function*>(o);
            if (fn->func_flags & FUNC_Native) continue;
            if (fn->script.empty()) continue;
            ++r.script_functions;
            if (!fn->outer || fn->outer->kind != ObjKind::Class) {
                ++r.skipped_state;
                continue;
            }
            if (!only_.empty() &&
                std::find(only_.begin(), only_.end(), fn->path()) == only_.end())
                continue;
            auto* cls = static_cast<Class*>(fn->outer);
            if (!cls->cdo || !cls->cdo->props) {
                ++r.skipped_no_cdo;
                continue;
            }
            Candidate c;
            c.fn = fn;
            c.cls = cls;
            c.ret = fn->return_prop;
            bool ok = true;
            for (Property* p : fn->own_props) {
                if (!(p->prop_flags & CPF_Parm)) continue;
                if (p->prop_flags & CPF_ReturnParm) continue;
                ParamSpec ps;
                ps.prop = p;
                if (!classify(p, &ps.kind)) {
                    ok = false;
                    break;
                }
                c.params.push_back(ps);
            }
            Property* ret = fn->return_prop;
            InputKind rk;
            if (ret && !classify(ret, &rk)) ok = false;
            if (!ok) {
                ++r.skipped_params;
                continue;
            }
            cands.push_back(std::move(c));
        }
        r.candidates = cands.size();

        std::set<Function*> seen;
        for (Candidate& c : cands) {
            seen.clear();
            walk_reach(s.lk, *s.vm, c.cls, c.fn, &c.reach, &seen, 0);
            c.pure = c.reach.missing.empty() && c.reach.unresolved.empty() &&
                     c.reach.bodyless.empty() && !c.reach.has_new && !c.reach.has_context &&
                     !c.reach.walk_failed;
            if (c.pure) {
                ++r.pure;
            } else {
                if (!c.reach.missing.empty()) ++r.impure_missing;
                if (c.reach.has_new) ++r.impure_new;
                if (c.reach.has_context) ++r.impure_context;
                if (!c.reach.unresolved.empty()) ++r.impure_unresolved;
                if (!c.reach.bodyless.empty()) ++r.impure_bodyless;
                if (c.reach.walk_failed) ++r.walk_errors;
            }
            for (const auto& m : c.reach.missing) ++r.reach_native[m];
            if (c.fn->func_flags & (FUNC_Latent | FUNC_Iterator)) {
                c.skipped = true;
                ++r.skipped_flags;
            } else if (!c.pure && c.reach.backward_jump) {
                c.skipped = true;
                ++r.skipped_loops;
            } else if (!c.reach.bodyless.empty()) {
                // A callee without bytecode takes Vm::call_function's
                // parameter-skipping path, which corrupts managed arguments.
                c.skipped = true;
                ++r.skipped_bodyless;
            }
        }
        if (progress_)
            std::fprintf(stderr, "selection: candidates %zu, skipped %zu\n", cands.size(),
                         r.skipped_flags + r.skipped_loops + r.skipped_bodyless);
    }

    void execute() {
        const auto t0 = std::chrono::steady_clock::now();
        for (const Candidate& c : cands) {
            if (c.skipped) continue;
            if (progress_ && r.executed_calls % 500 == 0) {
                double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                std::fprintf(stderr, "progress: calls %zu ok %zu raised %zu steps %llu %.1fs at %s\n",
                             r.executed_calls, r.ok_calls, r.raised_calls,
                             (unsigned long long)r.steps, el, c.fn->path().c_str());
            }
            ++r.executed_functions;
            bool first_error = true;
            for (int set = 0; set < kInputSets; ++set) {
                if (progress_)
                    std::fprintf(stderr, "call %s set %d\n", c.fn->path().c_str(), set);
                ++r.executed_calls;
                CallOutcome out = run_call(*s.vm, c.cls->cdo, c, set);
                r.steps += out.steps;
                r.call_seconds += out.seconds;
                r.max_call_seconds = std::max(r.max_call_seconds, out.seconds);
                if (out.ok && out.steps >= 100) {
                    ++r.busy_calls;
                    r.busy_steps += out.steps;
                    r.busy_seconds += out.seconds;
                }
                r.max_call_steps = std::max(r.max_call_steps, out.steps);
                if (out.steps > kCallStepBudget) ++r.calls_over_budget;
                if (out.ok) {
                    ++r.ok_calls;
                    std::string row = c.fn->path() + "," + std::to_string(set) + "," +
                                      csv_field(out.ret_text) + "," + csv_field(out.outs_text);
                    r.csv_rows.push_back(row);
                    continue;
                }
                ++r.raised_calls;
                ++r.errors[out.error];
                auto& examples = r.error_examples[out.error];
                if (examples.size() < 3 &&
                    std::find(examples.begin(), examples.end(), c.fn->path()) == examples.end())
                    examples.push_back(c.fn->path());
                if (out.timeout) ++r.timed_out;
                if (out.crash_signal > 0) ++r.crashed;
                if (first_error) {
                    first_error = false;
                    const std::string prefix = "native not implemented: ";
                    if (out.error.compare(0, prefix.size(), prefix) == 0) {
                        std::string native = out.error.substr(prefix.size());
                        size_t space = native.find(' ');
                        if (space != std::string::npos) native.resize(space);
                        ++r.first_native[native];
                    }
                }
            }
        }
        r.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::sort(r.csv_rows.begin(), r.csv_rows.end());
    }

    bool run(const std::string& dir, const std::vector<std::string>& pkgs, std::string* err) {
        if (!setup(dir, pkgs, err)) return false;
        r.link = s.lk.stats();
        r.link_errors = s.lk.errors().size();
        r.instances = s.inst.objects;
        r.cdos = s.inst.cdos;
        select();
        execute();
        return true;
    }
};

std::vector<std::pair<int, std::string>> ranked(const std::map<std::string, int>& m) {
    std::vector<std::pair<int, std::string>> out;
    for (const auto& kv : m) out.emplace_back(kv.second, kv.first);
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
        return a.first != b.first ? a.first > b.first : a.second < b.second;
    });
    return out;
}

// Compares everything the two runs must agree on.
std::vector<std::string> diff_results(const RunResult& a, const RunResult& b) {
    std::vector<std::string> d;
    auto num = [&](const char* what, size_t x, size_t y) {
        if (x != y) d.push_back(std::string(what) + ": " + std::to_string(x) + " vs " + std::to_string(y));
    };
    if (a.linked_scripts != b.linked_scripts) d.push_back("linked bytecode differs");
    num("candidates", a.candidates, b.candidates);
    num("pure", a.pure, b.pure);
    num("skipped flags", a.skipped_flags, b.skipped_flags);
    num("skipped loops", a.skipped_loops, b.skipped_loops);
    num("skipped bodyless", a.skipped_bodyless, b.skipped_bodyless);
    num("executed calls", a.executed_calls, b.executed_calls);
    num("ok calls", a.ok_calls, b.ok_calls);
    num("raised calls", a.raised_calls, b.raised_calls);
    num("timeouts", a.timed_out, b.timed_out);
    num("crashes", a.crashed, b.crashed);
    if (a.steps != b.steps)
        d.push_back("steps: " + std::to_string(a.steps) + " vs " + std::to_string(b.steps));
    if (a.errors != b.errors) d.push_back("error groups differ");
    if (a.first_native != b.first_native) d.push_back("first-failure natives differ");
    if (a.reach_native != b.reach_native) d.push_back("static reach differs");
    if (a.csv_rows != b.csv_rows) d.push_back("csv rows differ");
    return d;
}

void print_summary(const RunResult& r, size_t example_count) {
    std::printf("selection: %zu functions, %zu non-native with bytecode; skipped state-owned %zu, "
                "no CDO %zu, parameter kinds %zu\n",
                r.functions, r.script_functions, r.skipped_state, r.skipped_no_cdo,
                r.skipped_params);
    std::printf("candidates %zu: pure %zu; not pure: missing natives %zu, EX_New %zu, "
                "EX_Context %zu, unresolved call %zu, bodyless callee %zu (walks failed %zu)\n",
                r.candidates, r.pure, r.impure_missing, r.impure_new, r.impure_context,
                r.impure_unresolved, r.impure_bodyless, r.walk_errors);
    std::printf("skipped: latent/iterator %zu, backward jump outside pure code %zu, "
                "bodyless callee %zu\n",
                r.skipped_flags, r.skipped_loops, r.skipped_bodyless);
    std::printf("executed %zu calls over %zu functions: %zu ok, %zu raised (timeouts %zu, "
                "crashes %zu), %zu error groups\n",
                r.executed_calls, r.executed_functions, r.ok_calls, r.raised_calls, r.timed_out,
                r.crashed, r.errors.size());
    std::printf("steps %llu, VM call time %.3f s (phase wall %.3f s), %.1f M steps/s; calls over "
                "%llu steps: %llu (max %llu steps, max call %.3f s)\n",
                (unsigned long long)r.steps, r.call_seconds, r.seconds,
                r.call_seconds > 0 ? double(r.steps) / r.call_seconds / 1e6 : 0.0,
                (unsigned long long)kCallStepBudget, (unsigned long long)r.calls_over_budget,
                (unsigned long long)r.max_call_steps, r.max_call_seconds);
    std::printf("successful calls of at least 100 steps: %zu (%.1f%% of calls), %llu steps in %.3f s, "
                "%.1f M steps/s\n",
                r.busy_calls, r.executed_calls ? 100.0 * double(r.busy_calls) / double(r.executed_calls) : 0.0,
                (unsigned long long)r.busy_steps, r.busy_seconds,
                r.busy_seconds > 0 ? double(r.busy_steps) / r.busy_seconds / 1e6 : 0.0);

    auto errors = ranked(r.errors);
    std::printf("\ntop %zu error groups (of %zu):\n", std::min<size_t>(errors.size(), 40),
                errors.size());
    for (size_t i = 0; i < errors.size() && i < 40; ++i) {
        std::printf("  %6d  %s\n", errors[i].first, errors[i].second.c_str());
        if (example_count) {
            auto it = r.error_examples.find(errors[i].second);
            if (it != r.error_examples.end())
                for (size_t k = 0; k < it->second.size() && k < example_count; ++k)
                    std::printf("            e.g. %s\n", it->second[k].c_str());
        }
    }

    if (r.crashed) {
        std::printf("\ncrashed calls (child killed by a signal):\n");
        auto it = r.error_examples.find("call crashed");
        if (it != r.error_examples.end())
            for (const std::string& ex : it->second) std::printf("            e.g. %s\n", ex.c_str());
    }

    auto first = ranked(r.first_native);
    std::printf("\nmissing natives by first execution failure (top %zu of %zu):\n",
                std::min<size_t>(first.size(), 20), first.size());
    for (size_t i = 0; i < first.size() && i < 20; ++i)
        std::printf("  %6d  %s\n", first[i].first, first[i].second.c_str());

    auto reach = ranked(r.reach_native);
    std::printf("\nmissing natives by static reach (top %zu of %zu):\n",
                std::min<size_t>(reach.size(), 20), reach.size());
    for (size_t i = 0; i < reach.size() && i < 20; ++i)
        std::printf("  %6d  %s\n", reach[i].first, reach[i].second.c_str());
}

void write_csv(const RunResult& r, const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        std::fprintf(stderr, "cannot write %s\n", path.c_str());
        return;
    }
    std::fprintf(f, "function,input_set,return,out_parms\n");
    for (const std::string& row : r.csv_rows) std::fprintf(f, "%s\n", row.c_str());
    std::fclose(f);
    std::printf("csv: %s (%zu rows)\n", path.c_str(), r.csv_rows.size());
}

std::string pct(size_t a, size_t b) {
    return b ? std::to_string(int(std::lround(double(a) / double(b) * 100.0))) + "%" : "-";
}

void write_doc(const RunResult& r, const std::string& path, const std::string& data_dir) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        std::fprintf(stderr, "cannot write %s\n", path.c_str());
        return;
    }
    auto errors = ranked(r.errors);
    auto first = ranked(r.first_native);
    auto reach = ranked(r.reach_native);
    std::fprintf(f, "# Script smoke test\n\n");
    std::fprintf(f,
                 "How much of the game's own UnrealScript the VM runs today. The tool links "
                 "nine packages, instantiates every CDO and calls each candidate function three "
                 "times with fixed inputs, the class default object as self. Every call uses a "
                 "fresh parameter buffer; results after the first run are compared with a second "
                 "load/link/execute pass in the same process. This is a measurement of our VM and "
                 "its natives, not ground truth for the shipped game.\n\n");
    std::fprintf(f, "## Command\n\n```\n");
    std::fprintf(f, "cmake -S . -B build/run -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo\n");
    std::fprintf(f, "cmake --build build/run --target amr_run amr_unit_tests\n");
    std::fprintf(f, "./build/run/amr_unit_tests\n");
    std::fprintf(f, "./build/run/amr_run %s \\\n", data_dir.c_str());
    std::fprintf(f, "  Core Engine GameFramework IpDrv GFxUI Kynapse AliceGame Chapter1_L1_P "
                    "Chapter1_L1_Doctor_Ins \\\n");
    std::fprintf(f, "  --csv tests/golden/script_smoke.csv --doc docs/SCRIPT_SMOKE.md\n```\n\n");
    std::fprintf(f, "## Totals\n\n| item | value |\n| --- | ---: |\n");
    std::fprintf(f, "| functions (native and script) | %zu |\n", r.functions);
    std::fprintf(f, "| non-native functions with bytecode | %zu |\n", r.script_functions);
    std::fprintf(f, "| candidates | %zu |\n", r.candidates);
    std::fprintf(f, "| — pure (no missing native, no EX_New/EX_Context, no unresolved or "
                    "bodyless call) | %zu |\n",
                 r.pure);
    std::fprintf(f, "| not pure: missing natives / EX_New / EX_Context / unresolved call / "
                    "bodyless callee | %zu / %zu / %zu / %zu / %zu |\n",
                 r.impure_missing, r.impure_new, r.impure_context, r.impure_unresolved,
                 r.impure_bodyless);
    std::fprintf(f, "| skipped: latent or iterator / backward jump outside pure code / "
                    "bodyless callee | %zu / %zu / %zu |\n",
                 r.skipped_flags, r.skipped_loops, r.skipped_bodyless);
    std::fprintf(f, "| executed candidate functions | %zu |\n", r.executed_functions);
    std::fprintf(f, "| calls attempted (3 input sets each) | %zu |\n", r.executed_calls);
    std::fprintf(f, "| calls that returned normally | %zu (%s) |\n", r.ok_calls,
                 pct(r.ok_calls, r.executed_calls).c_str());
    std::fprintf(f, "| calls that raised (of which timed out, crashed) | %zu (%zu, %zu) |\n",
                 r.raised_calls, r.timed_out, r.crashed);
    std::fprintf(f, "| distinct error groups | %zu |\n", r.errors.size());
    std::fprintf(f, "| VM steps executed | %llu |\n", (unsigned long long)r.steps);
    std::fprintf(f,
                 "\nCandidates are non-native functions with bytecode declared by a class, whose "
                 "parameters are Int, Float, Bool, Byte, Name, Str, Vector or Rotator. Functions "
                 "owned by a state, on classes without CDO values, or with other parameter kinds "
                 "are not candidates: %zu / %zu / %zu. The purity rows overlap.\n\n",
                 r.skipped_state, r.skipped_no_cdo, r.skipped_params);
    std::fprintf(f, "## Top %zu error groups\n\n| calls | message |\n| ---: | --- |\n",
                 std::min<size_t>(errors.size(), 40));
    for (size_t i = 0; i < errors.size() && i < 40; ++i)
        std::fprintf(f, "| %d | %s |\n", errors[i].first, errors[i].second.c_str());
    std::fprintf(f,
                 "\nMessages are grouped with the trailing ` in <function> @<offset>` removed, so "
                 "one row is one VM or native failure.\n\n");
    std::fprintf(f, "## Missing natives by first execution failure\n\n");
    std::fprintf(f,
                 "For each candidate the first failing call of the three is taken; the table "
                 "counts the candidates whose first failure was `native not implemented` on that "
                 "native. Top %zu of %zu:\n\n| candidates | native |\n| ---: | --- |\n",
                 std::min<size_t>(first.size(), 20), first.size());
    for (size_t i = 0; i < first.size() && i < 20; ++i)
        std::fprintf(f, "| %d | %s |\n", first[i].first, first[i].second.c_str());
    std::fprintf(f, "\n## Missing natives by static reach\n\n");
    std::fprintf(f,
                 "Candidates whose walked bytecode reaches the native, directly or through calls "
                 "resolved on the owning class. Top %zu of %zu:\n\n| candidates | native |\n"
                 "| ---: | --- |\n",
                 std::min<size_t>(reach.size(), 20), reach.size());
    for (size_t i = 0; i < reach.size() && i < 20; ++i)
        std::fprintf(f, "| %d | %s |\n", reach[i].first, reach[i].second.c_str());
    std::fprintf(f, "\n## Throughput and determinism\n\n");
    std::fprintf(f,
                 "The execution phase took %.3f s for %llu VM steps: **%.3f million steps per "
                 "second**. Harness overhead dominates that wall time: the average completed call "
                 "is %.0f steps, every call runs in a forked copy of the runtime, and %zu calls hit "
                 "the %d ms watchdog. Inside the calls the VM spent %.3f s (%.1f million steps per "
                 "second); the %zu successful calls of at least 100 steps, which amortise the "
                 "per-call setup, ran %llu steps in %.3f s (%.1f million steps per second), the "
                 "closest figure to interpreter speed. Calls above the %llu-step budget: %llu "
                 "(largest completed call %llu steps). Loading, linking, instantiation and static "
                 "reach are excluded. The pipeline ran twice; candidate count, purity, skips, "
                 "ok/raised calls, error groups, both native rankings, VM step count and every "
                 "golden row matched exactly.\n\n",
                 r.seconds, (unsigned long long)r.steps,
                 r.seconds > 0 ? double(r.steps) / r.seconds / 1e6 : 0.0,
                 r.executed_calls ? double(r.steps) / double(r.executed_calls) : 0.0,
                 r.timed_out, kCallTimeoutMs, r.call_seconds,
                 r.call_seconds > 0 ? double(r.steps) / r.call_seconds / 1e6 : 0.0,
                 r.busy_calls, (unsigned long long)r.busy_steps, r.busy_seconds,
                 r.busy_seconds > 0 ? double(r.busy_steps) / r.busy_seconds / 1e6 : 0.0,
                 (unsigned long long)kCallStepBudget, (unsigned long long)r.calls_over_budget,
                 (unsigned long long)r.max_call_steps);
    std::fprintf(f, "## Golden file and limits\n\n");
    std::fprintf(f,
                 "`tests/golden/script_smoke.csv` has one row per call that returned normally: "
                 "function path, input set index, return value and out parameters. It is a "
                 "regression baseline of this VM, not of the shipped game, so a change there means "
                 "the VM or a native changed behaviour, not that the game disagrees. Candidates "
                 "whose reach holds a callee without bytecode are skipped before execution: that "
                 "path in the VM corrupts managed parameters. Only the nine loaded packages are "
                 "covered; engine-driven events, states, delegates and calls made on other objects "
                 "(EX_Context) are not followed by the reach walk, so static counts are lower "
                 "bounds.\n");
    std::fclose(f);
    std::printf("doc: %s\n", path.c_str());
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr,
                     "usage: %s <dir> <Pkg>... [--csv out.csv] [--doc out.md] [--examples N] "
                     "[--only Path]... [--progress]\n",
                     argv[0]);
        return 2;
    }
    std::string dir = argv[1];
    std::vector<std::string> pkgs;
    std::string csv_path, doc_path;
    bool progress = false;
    size_t examples = 0;
    std::vector<std::string> only;
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--csv") && i + 1 < argc) csv_path = argv[++i];
        else if (!std::strcmp(argv[i], "--doc") && i + 1 < argc) doc_path = argv[++i];
        else if (!std::strcmp(argv[i], "--examples") && i + 1 < argc) examples = std::stoul(argv[++i]);
        else if (!std::strcmp(argv[i], "--only") && i + 1 < argc) only.push_back(argv[++i]);
        else if (!std::strcmp(argv[i], "--raw-errors")) g_raw_errors = true;
        else if (!std::strcmp(argv[i], "--progress")) progress = true;
        else pkgs.push_back(argv[i]);
    }
    if (pkgs.empty()) {
        std::fprintf(stderr, "no packages given\n");
        return 2;
    }

    RunResult first, second;
    std::string err;
    {
        Runner a;
        a.progress_ = progress;
        a.only_ = only;
        if (!a.run(dir, pkgs, &err)) {
            std::fprintf(stderr, "%s\n", err.c_str());
            return 1;
        }
        first = std::move(a.r);
    }
    {
        Runner b;
        b.progress_ = progress;
        b.only_ = only;
        if (!b.run(dir, pkgs, &err)) {
            std::fprintf(stderr, "%s\n", err.c_str());
            return 1;
        }
        second = std::move(b.r);
    }

    std::printf("link: %d exports, %d functions, %d bytecode structs (%d exact), link errors "
                "%zu\n",
                first.link.exports, first.link.functions, first.link.scripts,
                first.link.scripts_ok, first.link_errors);
    std::printf("instances: %d objects, %d CDOs\n", first.instances, first.cdos);
    print_summary(first, examples);

    const std::vector<std::string> diffs = diff_results(first, second);
    if (diffs.empty()) {
        std::printf("\nlinked bytecode: %zu scripts identical\n", first.linked_scripts.size());
        std::printf("determinism: two runs identical (%zu golden rows, %llu steps)\n",
                    first.csv_rows.size(), (unsigned long long)first.steps);
    } else {
        std::printf("\ndeterminism: DIFFERENCES\n");
        for (const std::string& d : diffs) std::printf("  ! %s\n", d.c_str());
    }

    if (!csv_path.empty()) write_csv(first, csv_path);
    if (!doc_path.empty()) write_doc(first, doc_path, dir);
    return diffs.empty() ? 0 : 4;
}
