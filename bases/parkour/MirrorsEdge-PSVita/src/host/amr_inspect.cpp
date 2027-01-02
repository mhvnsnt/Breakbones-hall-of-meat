// Host inspection tool: links a set of unpacked packages and reports what the
// runtime understood. Usage:
//   amr_inspect <dir> <Pkg>...                  link and print stats + errors
//   amr_inspect <dir> <Pkg>... --disasm <path>  also list one struct's bytecode
//   amr_inspect <dir> <Pkg>... --check-script-boundaries  audit bytecode offsets
//   amr_inspect <dir> <Pkg>... --script-digests  linked scripts by canonical path
//   amr_inspect <dir> <Pkg>... --read-stats      instantiate, then list the
//     export body bytes read and never read, per package and per export class
#include <algorithm>
#include <array>
#include <map>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "core/cache_hash.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/script.h"

using namespace amr;

namespace {

// Compare scripts across cooks on one host. Linker ids and interned name
// indices depend on package order. Keep every other byte, including name
// numbers, numeric constants and branch operands. Include the position and
// kind of each substitution so two different operand streams cannot alias.
bool script_digests(const Linker& lk) {
    std::vector<std::string> rows;
    for (const Object* o : lk.objects()) {
        if (!o || (o->kind != ObjKind::Function && o->kind != ObjKind::State &&
                   o->kind != ObjKind::Class && o->kind != ObjKind::ScriptStruct)) continue;
        const auto& code = static_cast<const Struct*>(o)->script;
        if (code.empty()) continue;
        auto normalized = code;
        Sha256 hash;
        auto reference = [&](int32_t at, char kind, const std::string& path) {
            std::memset(normalized.data() + at, 0, sizeof(uint32_t));
            const auto key = NameTable::lower(path);
            const uint32_t size = uint32_t(key.size());
            hash.update(&kind, 1);
            hash.update(&at, sizeof at);
            hash.update(&size, sizeof size);
            hash.update(key.data(), key.size());
        };
        ScriptVisitor visitor;
        visitor.on_object_ref = [&](int32_t at, uint32_t id) {
            const auto* target = lk.object(id);
            reference(at, 'O', target ? target->path() : "");
        };
        visitor.on_name_ref = [&](int32_t at, Name name) {
            reference(at, 'N', names().text(name.index));
        };
        std::string error;
        if (!walk_script(*static_cast<const Struct*>(o), visitor, &error)) {
            std::fprintf(stderr, "%s: %s\n", o->path().c_str(), error.c_str());
            return false;
        }
        hash.update("\0", 1);
        hash.update(normalized.data(), normalized.size());
        rows.push_back(NameTable::lower(o->path()) + "\t" + sha256_hex(hash.digest()));
    }
    std::sort(rows.begin(), rows.end());
    for (const auto& row : rows) std::printf("script-sha256\t%s\n", row.c_str());
    return true;
}

bool check_script_boundaries(const Linker& lk) {
    struct Branch {
        int32_t at;
        int64_t target;
        int32_t expected;
    };
    size_t scripts = 0, functions = 0, tokens = 0, branches = 0, errors = 0;
    size_t context_skips = 0, mismatched_context_skips = 0, context_skips_into_operands = 0;
    for (const Object* o : lk.objects()) {
        if (!o || (o->kind != ObjKind::Function && o->kind != ObjKind::State &&
                   o->kind != ObjKind::Class && o->kind != ObjKind::ScriptStruct))
            continue;
        const auto& code = static_cast<const Struct*>(o)->script;
        if (code.empty()) continue;
        ++scripts;
        if (o->kind == ObjKind::Function) ++functions;
        std::vector<bool> token_start(code.size() + 1);
        token_start.back() = true;  // reaching the end also terminates execution
        std::vector<Branch> edges;
        std::vector<int32_t> ignored_context_targets;
        ScriptVisitor visitor;
        visitor.on_token = [&](int32_t at, uint8_t) { token_start[at] = true; ++tokens; };
        visitor.on_branch = [&](int32_t at, int64_t target, int32_t expected) {
            edges.push_back({at, target, expected});
        };
        visitor.on_context = [&](int32_t, uint16_t skip, int32_t start, int32_t end, uint8_t) {
            ++context_skips;
            // None contexts parse the sub-expression instead of taking the stored offset.
            if (start + skip != end) ignored_context_targets.push_back(start + skip);
        };
        visitor.on_object_ref = [&](int32_t at, uint32_t) {
            if (script_ptr_size(static_cast<const Struct*>(o)) == 4) return;
            if (!mem_u32(code.data() + at + 4)) return;
            std::printf("  ! %s @%d: nonzero object operand padding\n", o->path().c_str(), at);
            ++errors;
        };
        std::string err;
        if (!walk_script(*static_cast<const Struct*>(o), visitor, &err)) {
            std::printf("  ! %s: %s\n", o->path().c_str(), err.c_str());
            ++errors;
            continue;
        }
        mismatched_context_skips += ignored_context_targets.size();
        for (int32_t target : ignored_context_targets)
            if (size_t(target) < code.size() && !token_start[target]) ++context_skips_into_operands;
        for (const Branch& edge : edges) {
            ++branches;
            const uint8_t token = code[edge.at];
            const bool in_range = edge.target >= 0 && uint64_t(edge.target) <= code.size();
            const char* reason = nullptr;
            if (!in_range) reason = "outside bytecode";
            else if (edge.expected >= 0) {
                if (edge.target != edge.expected)
                    reason = token_start[edge.target] ? "wrong skip destination" : "inside an operand";
            } else if (!token_start[edge.target]) reason = "inside an operand";
            else if ((token == EX_Iterator || token == EX_DynArrayIterator) &&
                     (uint64_t(edge.target) == code.size() || code[edge.target] != EX_IteratorPop ||
                      !token_start[edge.target + 1]))
                reason = "iterator end does not close at IteratorPop";
            if (!reason) continue;
            std::printf("  ! %s @%d %s -> %lld: %s", o->path().c_str(), edge.at,
                        tok_name(token), (long long)edge.target, reason);
            if (edge.expected >= 0) std::printf(" (expected %d)", edge.expected);
            std::printf("\n");
            ++errors;
        }
    }
    const int link_failures = lk.stats().scripts_failed;
    std::printf("script boundaries: %zu functions, %zu scripts, %zu tokens, %zu branches, "
                "%zu findings, %d script link failures\n",
                functions, scripts, tokens, branches, errors, link_failures);
    std::printf("stored context skips: %zu/%zu disagree with the parsed expression length, "
                "%zu would enter operands\n",
                mismatched_context_skips, context_skips, context_skips_into_operands);
    return errors == 0 && link_failures == 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <dir> <Pkg>... [--disasm Path] [--errors N] [--check-script-boundaries] [--script-digests] [--list-synthesized]\n", argv[0]);
        return 2;
    }
    std::string dir = argv[1];
    std::vector<std::string> pkgs, disasm;
    size_t max_errors = 40;
    bool list_natives = false;
    bool list_synthesized = false;
    bool tokens = false;
    bool check_boundaries = false;
    bool digests = false;
    bool read_stats = false;
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--disasm") && i + 1 < argc) disasm.push_back(argv[++i]);
        else if (!std::strcmp(argv[i], "--errors") && i + 1 < argc) max_errors = std::stoul(argv[++i]);
        else if (!std::strcmp(argv[i], "--list-natives")) list_natives = true;
        else if (!std::strcmp(argv[i], "--list-synthesized")) list_synthesized = true;
        else if (!std::strcmp(argv[i], "--tokens")) tokens = true;
        else if (!std::strcmp(argv[i], "--check-script-boundaries")) check_boundaries = true;
        else if (!std::strcmp(argv[i], "--script-digests")) digests = true;
        else if (!std::strcmp(argv[i], "--read-stats")) read_stats = true;
        else pkgs.push_back(argv[i]);
    }
    Package::set_read_stats(read_stats);
    auto t0 = std::chrono::steady_clock::now();
    Linker lk;
    for (const auto& name : pkgs) {
        std::string err;
        auto p = Package::load_file(dir + "/" + name + ".upk", &err);
        if (!p) {
            std::fprintf(stderr, "%s: %s\n", name.c_str(), err.c_str());
            return 1;
        }
        const auto& s = p->summary();
        std::printf("%-24s v%d/%d engine %d cooker %d names %zu imports %zu exports %zu\n",
                    name.c_str(), s.version, s.licensee, s.engine_version, s.cooker_version,
                    p->name_map().size(), p->imports().size(), p->exports().size());
        lk.add_package(std::move(p));
    }
    auto t_load = std::chrono::steady_clock::now();
    lk.link();
    auto t1 = std::chrono::steady_clock::now();
    const LinkStats& st = lk.stats();
    std::printf("load: %.1f ms (%s), link: %.1f ms, %zu objects\n",
                std::chrono::duration<double, std::milli>(t_load - t0).count(),
                Package::mode_name(Package::default_mode()),
                std::chrono::duration<double, std::milli>(t1 - t_load).count(),
                lk.objects().size() - 1);
    std::printf("exports %d imports %d unresolved %d synthesized %d\n", st.exports, st.imports,
                st.imports_unresolved, st.imports_synthesized);
    std::printf("fields parsed %d failed %d (classes %d states %d functions %d)\n",
                st.fields_parsed, st.fields_failed, st.classes, st.states, st.functions);
    std::printf("bytecode: %d structs, %d exact, %d failed; %lld B disk -> %lld B memory\n",
                st.scripts, st.scripts_ok, st.scripts_failed, (long long)st.script_bytes_disk,
                (long long)st.script_bytes_mem);
    std::printf("native indices: %zu\n", lk.natives_by_index().size());
    if (list_synthesized) {
        for (const Object* o : lk.objects())
            if (o && o->synthesized) std::printf("synthesized %s\n", o->path().c_str());
    }
    size_t shown = 0;
    for (const auto& e : lk.errors()) {
        if (shown++ >= max_errors) break;
        std::printf("  ! %s\n", e.c_str());
    }
    if (lk.errors().size() > max_errors)
        std::printf("  ... %zu more\n", lk.errors().size() - max_errors);
    const bool boundaries_ok = !check_boundaries || check_script_boundaries(lk);
    if (digests && !script_digests(lk)) return 3;
    if (tokens) {
        // Static histogram of tokens and primitive cast kinds over all bytecode.
        uint64_t hist[256] = {}, casts[256] = {};
        std::map<int, std::array<uint64_t, 3>> ctx_hist;
        std::map<int, uint64_t> ctx_diff;
        std::map<int, size_t> switch_sizes, new_operands;
        for (Object* o : lk.objects()) {
            if (!o || (o->kind != ObjKind::Function && o->kind != ObjKind::State &&
                       o->kind != ObjKind::Class && o->kind != ObjKind::ScriptStruct))
                continue;
            auto* st = static_cast<Struct*>(o);
            if (st->script.empty()) continue;
            ScriptVisitor v;
            v.on_token = [&](int32_t at, uint8_t t) {
                ++hist[t < 0x60 ? t : (t < 0x70 ? 0x60 : 0x70)];
                if (t == EX_PrimitiveCast) ++casts[st->script[size_t(at) + 1]];
                if (st->package && st->package->summary().is_me()) {
                    const auto& code = st->script;
                    if (t == EX_Switch) {
                        const auto size = mem_u16(code.data() + at + 1);
                        ++switch_sizes[size];
                        if (!size) std::printf("zero-size switch %s @%d\n", o->path().c_str(), at);
                    }
                    if (t == EX_New) {
                        int32_t p = at + 1;
                        for (int i = 0; i < 4 && p >= 0; ++i)
                            p = script_expr_end(code.data(), int32_t(code.size()), p, st);
                        if (size_t(p) < code.size()) ++new_operands[code[p]];
                    }
                }
            };
            v.on_context = [&](int32_t, uint16_t skip, int32_t a, int32_t b, uint8_t sub) {
                int32_t size = b - a;
                int bucket = skip == size ? 0 : skip == size - 1 ? 1 : 2;
                ++ctx_hist[sub][bucket];
                if (skip != size) ++ctx_diff[int(skip) - size];
            };
            walk_script(*st, v, nullptr);
        }
        for (auto& kv : ctx_diff)
            std::printf("context skip-size %+d: %llu\n", kv.first, (unsigned long long)kv.second);
        for (const auto& kv : switch_sizes) std::printf("switch size %d: %zu\n", kv.first, kv.second);
        for (const auto& kv : new_operands) std::printf("new operand 5 %02X: %zu\n", kv.first, kv.second);
        for (auto& kv : ctx_hist)
            std::printf("context sub %02X %-20s skip==size %6llu  skip==size-1 %6llu  other %6llu\n", kv.first,
                        tok_name(kv.first), (unsigned long long)kv.second[0],
                        (unsigned long long)kv.second[1], (unsigned long long)kv.second[2]);
        for (int t = 0; t < 0x71; ++t)
            if (hist[t]) std::printf("tok %02X %-22s %8llu\n", t, tok_name(uint8_t(t)), (unsigned long long)hist[t]);
        for (int c = 0; c < 256; ++c)
            if (casts[c]) std::printf("cast %02X %8llu\n", c, (unsigned long long)casts[c]);
    }
    if (list_natives) {
        std::vector<std::pair<int, Function*>> v(lk.natives_by_index().begin(), lk.natives_by_index().end());
        std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first < b.first; });
        for (auto& kv : v) {
            Function* fn = kv.second;
            std::string sig;
            for (Property* pr : fn->own_props) {
                if (!(pr->prop_flags & CPF_Parm)) continue;
                if (!sig.empty()) sig += ", ";
                if (pr->prop_flags & CPF_ReturnParm) sig += "ret:";
                else if (pr->prop_flags & CPF_OutParm) sig += "out ";
                if (pr->prop_flags & CPF_OptionalParm) sig += "opt ";
                sig += prop_kind_name(pr->pk);
                if (pr->pk == PropKind::Struct && pr->ref) sig += "<" + names().str(pr->ref->name) + ">";
            }
            std::printf("%4d %-40s flags %08X prec %d (%s)\n", kv.first, fn->path().c_str(),
                        fn->func_flags, fn->oper_precedence, sig.c_str());
        }
    }
    for (const auto& path : disasm) {
        Object* o = lk.find(path);
        if (!o || (o->kind != ObjKind::Function && o->kind != ObjKind::State &&
                   o->kind != ObjKind::Class && o->kind != ObjKind::ScriptStruct)) {
            std::printf("no struct %s\n", path.c_str());
            continue;
        }
        std::printf("== %s\n%s", o->path().c_str(), disassemble(lk, static_cast<Struct*>(o)).c_str());
    }
    if (read_stats) {
        // Instantiating is what reads the instance bodies: the linker alone
        // only parses the field bodies.
        InstanceStats inst;
        auto ti = std::chrono::steady_clock::now();
        instantiate_all(lk, &inst);
        auto ti_end = std::chrono::steady_clock::now();
        std::printf("\ninstantiate: %.1f ms, %d objects (%d cdos, %d archetypes, %d struct "
                    "defaults), %d tags, %d failures\n",
                    std::chrono::duration<double, std::milli>(ti_end - ti).count(), inst.objects,
                    inst.cdos, inst.archetypes, inst.struct_defaults, inst.tags_parsed,
                    inst.failures);
        // Per package and per export class: body bytes asked for, bytes the
        // parsers reached (the prefix they need), and bytes never touched.
        uint64_t tot_file = 0, tot_body = 0, tot_read = 0, tot_used = 0, tot_never = 0;
        uint64_t tot_loaded = 0, tot_io = 0, tot_tables = 0;
        std::printf("\n%-24s %10s %10s %10s %10s %10s %9s\n", "package", "exportB", "bodyB",
                    "readB", "usedB", "neverB", "ioB");
        for (const auto& up : lk.packages()) {
            const Package& p = *up;
            uint64_t loaded = 0;
            for (size_t e = 0; e < p.exports().size(); ++e) loaded += p.body_bytes_loaded(e);
            tot_file += p.file_size();
            tot_body += p.export_bytes_total();
            tot_read += p.export_bytes_read();
            tot_used += p.export_body_bytes_used();
            tot_never += p.export_bytes_total() - p.export_bytes_read();
            tot_loaded += loaded;
            tot_io += p.file_bytes_read();
            tot_tables += p.table_bytes_read();
            std::printf("%-24s %10llu %10llu %10llu %10llu %10llu %9llu\n", p.name().c_str(),
                        (unsigned long long)p.export_bytes_total(), (unsigned long long)loaded,
                        (unsigned long long)p.export_bytes_read(),
                        (unsigned long long)p.export_body_bytes_used(),
                        (unsigned long long)(p.export_bytes_total() - p.export_bytes_read()),
                        (unsigned long long)p.file_bytes_read());
        }
        std::printf("%-24s %10llu %10llu %10llu %10llu %10llu %9llu\n", "total",
                    (unsigned long long)tot_body, (unsigned long long)tot_loaded,
                    (unsigned long long)tot_read, (unsigned long long)tot_used,
                    (unsigned long long)tot_never, (unsigned long long)tot_io);
        uint64_t opened = 0, all_exports = 0;
        for (const auto& up : lk.packages()) {
            opened += up->exports_read();
            all_exports += up->exports().size();
            if (!up->io_error().empty()) std::printf("  io error: %s\n", up->io_error().c_str());
        }
        std::printf("mode %s, package files %llu B on disk, tables read %llu B, "
                    "exports opened %llu of %llu\n",
                    Package::mode_name(Package::default_mode()), (unsigned long long)tot_file,
                    (unsigned long long)tot_tables, (unsigned long long)opened,
                    (unsigned long long)all_exports);

        // A streamed body is cut at the end of its tag list. Any parse that
        // asked for more is listed here: the prefix would be wrong for it.
        size_t overruns = 0;
        for (const auto& up : lk.packages()) {
            const Package& p = *up;
            for (size_t e = 0; e < p.exports().size(); ++e) {
                if (!p.export_overrun(e)) continue;
                if (overruns++ < 10)
                    std::printf("  overrun %s.%s (%s) size %d loaded %zu\n", p.name().c_str(),
                                names().str(p.exports()[e].name).c_str(),
                                p.class_name_of_export(e).c_str(), p.exports()[e].serial_size,
                                p.body_bytes_loaded(e));
            }
        }
        std::printf("body overruns: %zu\n", overruns);

        // Largest gaps between the prefix the loader kept and what the parsers
        // asked for, to show where an instance body could not be trimmed.
        struct Row {
            std::string who;
            uint64_t body = 0, waste = 0;
        };
        std::vector<Row> waste;
        for (const auto& up : lk.packages()) {
            const Package& p = *up;
            for (size_t e = 0; e < p.exports().size(); ++e) {
                const size_t loaded = p.body_bytes_loaded(e);
                const size_t used = p.export_body_bytes_used(e);
                if (loaded <= used) continue;
                Row row{p.name() + "." + names().str(p.exports()[e].name) + " (" +
                            p.class_name_of_export(e) + ")",
                        uint64_t(std::max(p.exports()[e].serial_size, 0)),
                        uint64_t(loaded - used)};
                waste.push_back(row);
            }
        }
        std::sort(waste.begin(), waste.end(),
                  [](const Row& a, const Row& b) { return a.waste > b.waste; });
        for (size_t i = 0; i < waste.size() && i < 10; ++i)
            std::printf("  kept %8llu B more than parsed of %8llu: %s\n",
                        (unsigned long long)waste[i].waste,
                        (unsigned long long)waste[i].body, waste[i].who.c_str());

        struct ClassRow {
            uint64_t body = 0, read = 0, loaded = 0, used = 0;
            int exports = 0, read_exports = 0;
        };
        std::map<std::string, ClassRow> rows;
        for (const auto& up : lk.packages()) {
            const Package& p = *up;
            for (size_t e = 0; e < p.exports().size(); ++e) {
                ClassRow& r = rows[p.class_name_of_export(e)];
                const uint64_t sz = uint64_t(std::max(p.exports()[e].serial_size, 0));
                r.body += sz;
                r.loaded += p.body_bytes_loaded(e);
                r.used += p.export_body_bytes_used(e);
                ++r.exports;
                if (p.export_read_count(e)) {
                    r.read += sz;
                    ++r.read_exports;
                }
            }
        }
        std::printf("\n%-28s %8s %10s %10s %10s %10s\n", "export class", "exports", "bodyB",
                    "keptB", "usedB", "neverB");
        std::vector<std::pair<std::string, ClassRow>> sorted(rows.begin(), rows.end());
        std::sort(sorted.begin(), sorted.end(),
                  [](const auto& a, const auto& b) { return a.second.loaded > b.second.loaded; });
        for (const auto& kv : sorted)
            std::printf("%-28s %8d %10llu %10llu %10llu %10llu\n", kv.first.c_str(),
                        kv.second.exports, (unsigned long long)kv.second.body,
                        (unsigned long long)kv.second.loaded,
                        (unsigned long long)kv.second.used,
                        (unsigned long long)(kv.second.body - kv.second.read));
    }
    return st.fields_failed || st.scripts_failed || !boundaries_ok ? 3 : 0;
}
