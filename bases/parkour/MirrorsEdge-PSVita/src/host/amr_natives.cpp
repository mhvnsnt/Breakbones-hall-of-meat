// Native function inventory tool. Links a set of unpacked packages and reports
// every script function with FUNC_Native, plus how often each is referenced by
// the bytecode, so the runtime knows which engine natives to implement first.
//
//   amr_natives <dir> <Pkg>... [--csv out.csv]
//
// Call kinds counted separately, per native:
//   index_calls   EX_FirstNative / EX_ExtendedNative -> Linker::natives_by_index()
//   final_calls   EX_FinalFunction whose target Function has FUNC_Native
//   virtual_name_calls  EX_VirtualFunction / EX_GlobalFunction by name
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/linker.h"
#include "core/script.h"
#include "core/vm.h"

using namespace amr;

namespace {

struct Native {
    Function* fn = nullptr;
    std::string package;
    std::string owner;  // outer path: class (or state) that declares the function
    std::string name;
    int inative = 0;
    std::string flags;
    std::string params;
    uint64_t index_calls = 0;
    uint64_t final_calls = 0;
    uint64_t virtual_calls = 0;
    std::set<std::string> callers;
    uint64_t total() const { return index_calls + final_calls + virtual_calls; }
};

std::string flags_string(uint32_t f) {
    static const struct {
        uint32_t bit;
        const char* text;
    } table[] = {
        {FUNC_Final, "Final"},         {FUNC_Static, "Static"},
        {FUNC_Event, "Event"},         {FUNC_Latent, "Latent"},
        {FUNC_Iterator, "Iterator"},   {FUNC_Operator, "Operator"},
        {FUNC_PreOperator, "PreOperator"}, {FUNC_Simulated, "Simulated"},
        {FUNC_Const, "Const"},
    };
    std::string out;
    for (const auto& e : table) {
        if (!(f & e.bit)) continue;
        if (!out.empty()) out += ',';
        out += e.text;
    }
    return out.empty() ? "none" : out;
}

std::string params_string(const Function* fn) {
    std::string out;
    for (Property* pr : fn->own_props) {
        if (!(pr->prop_flags & CPF_Parm)) continue;
        if (!out.empty()) out += ", ";
        if (pr->prop_flags & CPF_ReturnParm) out += "return ";
        else if (pr->prop_flags & CPF_OutParm) out += "out ";
        if (pr->prop_flags & CPF_OptionalParm) out += "opt ";
        out += prop_kind_name(pr->pk);
        out += ' ';
        out += names().str(pr->name);
    }
    return out;
}

std::string csv_field(const std::string& s) {
    if (s.find_first_of(",\"\n") == std::string::npos) return s;
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += "\"\"";
        else out += c;
    }
    out += '"';
    return out;
}

std::string lower(const std::string& s) { return NameTable::lower(s); }

bool is_struct_kind(ObjKind k) {
    return k == ObjKind::Function || k == ObjKind::State || k == ObjKind::Class ||
           k == ObjKind::ScriptStruct;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <dir> <Pkg>... [--csv out.csv] [--core-bindings]\n", argv[0]);
        return 2;
    }
    std::string dir = argv[1];
    std::vector<std::string> pkgs;
    std::string csv_path;
    bool core_bindings = false;
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--csv") && i + 1 < argc) csv_path = argv[++i];
        else if (!std::strcmp(argv[i], "--core-bindings")) core_bindings = true;
        else pkgs.push_back(argv[i]);
    }

    Linker lk;
    for (const auto& name : pkgs) {
        std::string err;
        auto p = Package::load_file(dir + "/" + name + ".upk", &err);
        if (!p) {
            std::fprintf(stderr, "%s: %s\n", name.c_str(), err.c_str());
            return 1;
        }
        lk.add_package(std::move(p));
    }
    lk.link();
    const LinkStats& st = lk.stats();
    std::printf("link: exports %d imports %d unresolved %d synthesized %d, functions %d, "
                "bytecode %d structs (%d exact, %d failed); link errors %zu\n",
                st.exports, st.imports, st.imports_unresolved, st.imports_synthesized,
                st.functions, st.scripts, st.scripts_ok, st.scripts_failed, lk.errors().size());

    // Inventory: every Function with FUNC_Native.
    std::vector<Native> natives;
    std::unordered_map<const Function*, size_t> row_of;
    for (Object* o : lk.objects()) {
        if (!o || o->kind != ObjKind::Function) continue;
        auto* fn = static_cast<Function*>(o);
        if (!(fn->func_flags & FUNC_Native)) continue;
        Native n;
        n.fn = fn;
        n.package = fn->package ? fn->package->name() : "(no package)";
        n.owner = fn->outer ? fn->outer->path() : "(no outer)";
        n.name = names().str(fn->name);
        n.inative = fn->inative;
        n.flags = flags_string(fn->func_flags);
        n.params = params_string(fn);
        row_of.emplace(fn, natives.size());
        natives.push_back(std::move(n));
    }

    // One walk over all memory bytecode. Calls are recorded per enclosing Struct
    // (the function/state whose script holds the call site).
    std::map<std::string, std::pair<uint64_t, std::set<std::string>>> name_calls;  // lower name -> count, callers
    uint64_t index_total = 0, final_total = 0, final_sites_total = 0;
    uint64_t unresolved_index_calls = 0;
    std::set<int> unresolved_indices;
    int walks_failed = 0;
    const auto& by_index = lk.natives_by_index();

    for (Object* o : lk.objects()) {
        if (!o || !is_struct_kind(o->kind)) continue;
        Struct* s = static_cast<Struct*>(o);
        if (s->script.empty()) continue;
        const std::string caller = o->path();
        ScriptVisitor v;
        v.on_native = [&](int32_t, int idx) {
            ++index_total;
            auto it = by_index.find(idx);
            if (it == by_index.end()) {
                ++unresolved_index_calls;
                unresolved_indices.insert(idx);
                return;
            }
            auto row = row_of.find(it->second);
            if (row == row_of.end()) return;
            ++natives[row->second].index_calls;
            natives[row->second].callers.insert(caller);
        };
        v.on_function_ref = [&](int32_t, uint32_t id) {
            ++final_sites_total;
            Object* t = lk.object(id);
            if (!t || t->kind != ObjKind::Function) return;
            auto* fn = static_cast<Function*>(t);
            if (!(fn->func_flags & FUNC_Native)) return;
            auto row = row_of.find(fn);
            if (row == row_of.end()) return;
            ++final_total;
            ++natives[row->second].final_calls;
            natives[row->second].callers.insert(caller);
        };
        v.on_virtual_call = [&](int32_t, Name nm) {
            auto& e = name_calls[lower(names().str(nm))];
            ++e.first;
            e.second.insert(caller);
        };
        std::string err;
        if (!walk_script(*s, v, &err)) ++walks_failed;
    }

    // Attribute virtual-name calls to natives with that name. Several classes can
    // declare the same name; the name's call count is reported once in totals and
    // copied onto every candidate row (the CSV caller sum therefore double counts
    // ambiguous names).
    std::unordered_map<std::string, std::vector<size_t>> by_name;
    for (size_t i = 0; i < natives.size(); ++i) by_name[lower(natives[i].name)].push_back(i);
    uint64_t virtual_total = 0, virtual_script_total = 0;
    size_t virtual_script_names = 0;
    for (const auto& kv : name_calls) {
        auto it = by_name.find(kv.first);
        if (it == by_name.end()) {
            virtual_script_total += kv.second.first;
            ++virtual_script_names;
            continue;
        }
        virtual_total += kv.second.first;
        for (size_t row : it->second) {
            natives[row].virtual_calls += kv.second.first;
            natives[row].callers.insert(kv.second.second.begin(), kv.second.second.end());
        }
    }

    // ---- summary ---------------------------------------------------------
    std::printf("natives: %zu\n", natives.size());

    struct PkgStat {
        size_t natives = 0, by_index = 0, by_name = 0;
        uint64_t index_calls = 0;
    };
    std::map<std::string, PkgStat> per_package;
    size_t index_dispatched = 0, name_dispatched = 0;
    for (const Native& n : natives) {
        PkgStat& s = per_package[n.package];
        ++s.natives;
        s.index_calls += n.index_calls;
        if (n.inative != 0) {
            ++s.by_index;
            ++index_dispatched;
        } else {
            ++s.by_name;
            ++name_dispatched;
        }
    }
    std::printf("natives per package (natives, index, name, index calls):\n");
    for (const auto& kv : per_package)
        std::printf("  %-28s %5zu %5zu %5zu %8llu\n", kv.first.c_str(), kv.second.natives,
                    kv.second.by_index, kv.second.by_name,
                    (unsigned long long)kv.second.index_calls);
    std::printf("dispatch: %zu by index (inative != 0), %zu by name (inative == 0)\n",
                index_dispatched, name_dispatched);

    size_t referenced = 0, unreferenced = 0;
    for (const Native& n : natives) {
        if (n.total() > 0) ++referenced;
        else ++unreferenced;
    }
    std::printf("static references: %llu (index %llu, final %llu, virtual-name %llu)\n",
                (unsigned long long)(index_total + final_total + virtual_total),
                (unsigned long long)index_total, (unsigned long long)final_total,
                (unsigned long long)virtual_total);
    std::printf("final-call sites: %llu, of which %llu target a native\n",
                (unsigned long long)final_sites_total, (unsigned long long)final_total);
    std::printf("natives referenced at least once: %zu of %zu\n", referenced, natives.size());
    std::printf("natives with zero static references: %zu\n", unreferenced);
    std::printf("virtual-name calls to script functions (no native target): %llu calls, %zu names\n",
                (unsigned long long)virtual_script_total, virtual_script_names);
    std::printf("unresolved native indices: %llu calls, %zu indices; bytecode walks failed %d\n",
                (unsigned long long)unresolved_index_calls, unresolved_indices.size(), walks_failed);

    // Ambiguous virtual names: same name declared by natives in several classes.
    std::vector<std::pair<std::string, std::vector<size_t>>> ambiguous;
    for (const auto& kv : by_name)
        if (kv.second.size() > 1) ambiguous.push_back(kv);
    std::sort(ambiguous.begin(), ambiguous.end(), [&](const auto& a, const auto& b) {
        size_t ca = 0, cb = 0;
        auto ia = name_calls.find(a.first), ib = name_calls.find(b.first);
        if (ia != name_calls.end()) ca = size_t(ia->second.first);
        if (ib != name_calls.end()) cb = size_t(ib->second.first);
        return ca != cb ? ca > cb : a.first < b.first;
    });
    size_t ambiguous_with_calls = 0;
    for (const auto& a : ambiguous)
        if (name_calls.count(a.first)) ++ambiguous_with_calls;
    std::printf("ambiguous virtual names (shared by natives in several classes): %zu, of which called %zu\n",
                ambiguous.size(), ambiguous_with_calls);
    for (const auto& a : ambiguous) {
        auto it = name_calls.find(a.first);
        if (it == name_calls.end()) continue;
        std::printf("  %s  %llu calls  candidates:", names().str(names().make(a.first)).c_str(),
                    (unsigned long long)it->second.first);
        for (size_t row : a.second) std::printf(" %s", natives[row].owner.c_str());
        std::printf("\n");
    }

    std::vector<size_t> order(natives.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        if (natives[a].total() != natives[b].total())
            return natives[a].total() > natives[b].total();
        return natives[a].fn->path() < natives[b].fn->path();
    });
    std::printf("top 60 by static call count (index + final + virtual-name):\n");
    std::printf("  %8s %8s %8s %8s %6s  %s\n", "calls", "index", "final", "virtual", "inative",
                "function");
    size_t shown = 0;
    for (size_t i : order) {
        if (shown++ >= 60) break;
        const Native& n = natives[i];
        std::printf("  %8llu %8llu %8llu %8llu %6d  %s\n", (unsigned long long)n.total(),
                    (unsigned long long)n.index_calls, (unsigned long long)n.final_calls,
                    (unsigned long long)n.virtual_calls, n.inative, n.fn->path().c_str());
    }

    if (lk.errors().size() > 0) {
        std::printf("link errors (first 10 of %zu):\n", lk.errors().size());
        for (size_t i = 0; i < lk.errors().size() && i < 10; ++i)
            std::printf("  ! %s\n", lk.errors()[i].c_str());
    }

    // ---- CSV -------------------------------------------------------------
    if (!csv_path.empty()) {
        std::unique_ptr<Vm> vm;
        if (core_bindings) {
            vm = std::make_unique<Vm>(lk);
            vm->register_core_natives();
        }
        std::vector<size_t> rows(natives.size());
        for (size_t i = 0; i < rows.size(); ++i) rows[i] = i;
        std::sort(rows.begin(), rows.end(), [&](size_t a, size_t b) {
            const Native& x = natives[a];
            const Native& y = natives[b];
            if (x.package != y.package) return x.package < y.package;
            if (x.owner != y.owner) return x.owner < y.owner;
            if (x.name != y.name) return x.name < y.name;
            return x.inative < y.inative;
        });
        FILE* f = std::fopen(csv_path.c_str(), "wb");
        if (!f) {
            std::fprintf(stderr, "cannot write %s\n", csv_path.c_str());
            return 1;
        }
        std::fprintf(f, "package,class,function,inative,flags,params,index_calls,final_calls,"
                        "virtual_name_calls,distinct_callers%s\n",
                        vm ? ",core_registry,static_evidence" : "");
        for (size_t i : rows) {
            const Native& n = natives[i];
            std::fprintf(f, "%s,%s,%s,%d,%s,%s,%llu,%llu,%llu,%zu",
                         csv_field(n.package).c_str(), csv_field(n.owner).c_str(),
                         csv_field(n.name).c_str(), n.inative, csv_field(n.flags).c_str(),
                         csv_field(n.params).c_str(), (unsigned long long)n.index_calls,
                         (unsigned long long)n.final_calls, (unsigned long long)n.virtual_calls,
                         n.callers.size());
            if (vm) {
                const char* evidence = n.index_calls || n.final_calls ? "direct" :
                                       n.virtual_calls ? "name_candidate" : "declaration";
                std::fprintf(f, ",%s,%s", vm->native_of(n.fn) ? "bound" : "unbound", evidence);
            }
            std::fputc('\n', f);
        }
        const bool failed = std::ferror(f);
        if (std::fclose(f) || failed) return 1;
        std::printf("csv: %s (%zu rows)\n", csv_path.c_str(), natives.size());
    }
    return core_bindings && (walks_failed || unresolved_index_calls || !lk.errors().empty() ||
                             st.fields_failed || st.scripts_failed || st.imports_unresolved) ? 3 : 0;
}
