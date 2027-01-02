// What the story chapters ask of the engine that the runtime does not have.
//   me_gaps <data root> <ALC3 dir> <classes.tsv> [calls]
// classes.tsv: chapter <tab> class <tab> objects. tools/me_campaign_gaps.py writes it and reads
// the output:
//   native <chapter> <missing native> <calling functions> <one caller>
//   action <chapter> <Kismet class> <objects> <1 when a script runs its activation>
//   class <chapter> <class that the chapter can create>
//   used <chapter> <native that we have> <calling functions>
// With `calls` the calls themselves, for tools/me_missing_natives.py:
//   node <chapter> <function or state> <S state, E event, X exec, D delegate, or ->
//   call <chapter> <caller> <target> <places> <final | type: the class of the receiver allows it | any: that class is
//        unknown> <script, none, or our native in bytes from main>
//   name <chapter> <caller> <function that a name constant of the caller could mean, for timers and delegates>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/me_runtime.h"
#include "core/me_world.h"
#include "core/streaming.h"
#include "core/props.h"
#include "core/script.h"

namespace {
using namespace amr;

struct Virtual {
    Name name;
    const Class* on;  // class of the receiver, nullptr when the bytecode does not say
    bool self;
};

struct Calls {
    std::vector<const Function*> missing, present;
    std::vector<Name> by_name;
    std::vector<const Class*> named;  // class constants: what the script spawns or creates
    std::vector<const Function*> final;
    std::vector<Virtual> virtuals;
    std::vector<Name> constants;
};

struct Survey {
    const Vm& vm;
    const Linker& lk;
    std::unordered_map<const Struct*, Calls> calls;

    bool absent(const Function* fn) const {
        return fn && (fn->func_flags & FUNC_Native) && !vm.native_of(fn);
    }
    static const Class* owner_class(const Object* node) {
        for (; node; node = node->outer)
            if (const auto* cls = dynamic_cast<const Class*>(node)) return cls;
        return nullptr;
    }
    static bool native(const Function* fn) { return fn && (fn->func_flags & FUNC_Native); }
    void keep(Calls& calls, const Function* fn) const {
        if (native(fn)) (absent(fn) ? calls.missing : calls.present).push_back(fn);
    }
    const Calls& of(const Struct* node) {
        auto [it, fresh] = calls.try_emplace(node);
        if (!fresh || node->script.empty()) return it->second;
        ScriptVisitor v;
        v.on_function_ref = [&](int32_t, uint32_t id) {
            const auto* fn = id < lk.objects().size() ? dynamic_cast<const Function*>(lk.objects()[id]) : nullptr;
            keep(it->second, fn);
            if (fn) it->second.final.push_back(fn);
        };
        uint8_t token = 0;
        std::map<int32_t, uint8_t> tokens;
        std::map<int32_t, const Object*> refs;
        std::map<int32_t, int32_t> member;  // context expression to its member, and back
        std::map<int32_t, int32_t> receiver;
        std::vector<std::pair<int32_t, Name>> named_calls;
        v.on_token = [&](int32_t at, uint8_t t) { tokens[at] = token = t; };
        v.on_context = [&](int32_t at, uint16_t, int32_t start, int32_t, uint8_t) { member[at] = start; receiver[start] = at + 1; };
        v.on_name_ref = [&](int32_t, Name name) { if (token == EX_NameConst || token == EX_DelegateProperty || token == EX_InstanceDelegate) it->second.constants.push_back(name); };
        v.on_object_ref = [&](int32_t at, uint32_t id) {
            if (id < lk.objects().size()) refs[at] = lk.objects()[id];
            if (token != EX_ObjectConst || id >= lk.objects().size()) return;
            if (const auto* cls = dynamic_cast<const Class*>(lk.objects()[id])) it->second.named.push_back(cls);
        };
        v.on_native = [&](int32_t, int index) {
            const auto found = lk.natives_by_index().find(index);
            if (found != lk.natives_by_index().end()) {
                keep(it->second, found->second);
                it->second.final.push_back(found->second);
            }
        };
        v.on_virtual_call = [&](int32_t at, Name name) {
            it->second.by_name.push_back(name);
            named_calls.push_back({at - 1, name});
        };
        std::string error;
        if (!walk_script(*node, v, &error))
            std::fprintf(stderr, "%s: %s\n", node->path().c_str(), error.c_str());
        // The class of an object expression, as far as its own tokens tell it.
        const std::function<const Class*(int32_t)> type = [&](int32_t at) -> const Class* {
            const auto t = tokens.find(at);
            const auto ref = refs.find(at + 1);
            const auto* object = ref == refs.end() ? nullptr : ref->second;
            const auto of_property = [](const Property* p) -> const Class* {
                if (p && p->pk == PropKind::Array) p = prop_inner(p);
                return p ? dynamic_cast<const Class*>(p->ref) : nullptr;
            };
            if (t == tokens.end()) return nullptr;
            switch (t->second) {
            case EX_LocalVariable: case EX_InstanceVariable: case EX_DefaultVariable: case EX_LocalOutVariable:
                return of_property(dynamic_cast<const Property*>(object));
            case EX_DynamicCast: return dynamic_cast<const Class*>(object);
            case EX_ObjectConst: return dynamic_cast<const Class*>(object) ? static_cast<const Class*>(object) : object ? object->cls : nullptr;
            case EX_Self: return dynamic_cast<const Class*>(owner_class(node));
            case EX_FinalFunction: {
                const auto* fn = dynamic_cast<const Function*>(object);
                return fn ? of_property(fn->return_prop) : nullptr;
            }
            case EX_Context: case EX_ClassContext: return member.count(at) ? type(member.at(at)) : nullptr;
            default: return nullptr;
            }
        };
        for (const auto& [at, name] : named_calls) {
            const auto on = receiver.find(at);
            const bool self = on == receiver.end();
            it->second.virtuals.push_back({name, self ? owner_class(node) : type(on->second), self});
        }
        return it->second;
    }
};

// Classes that the defaults of an object name: controllers, weapons, moves, inventories.
void default_classes(const Struct* type, const uint8_t* data, std::vector<const Class*>& out) {
    if (!type || !data) return;
    for (const auto* p : type->all_props) {
        for (int i = 0; i < p->array_dim; ++i) {
            const uint8_t* at = data + p->offset + size_t(i) * prop_element_stride(p);
            const Property* item = p;
            int count = 1;
            if (p->pk == PropKind::Array) {
                ScriptArray a;
                std::memcpy(&a, at, sizeof a);
                item = prop_inner(p);
                at = static_cast<const uint8_t*>(a.data);
                count = a.num;
            }
            for (int n = 0; item && n < count; ++n) {
                const uint8_t* v = at + size_t(n) * prop_element_stride(item);
                if (item->pk == PropKind::Struct) default_classes(prop_struct_type(item), v, out);
                if (item->pk != PropKind::Class) continue;
                Object* target;
                std::memcpy(&target, v, sizeof target);
                if (const auto* cls = dynamic_cast<const Class*>(target)) out.push_back(cls);
            }
        }
    }
}

using ByName = std::unordered_map<uint64_t, std::vector<const Function*>>;

bool derives(const Class* cls, const Class* from) {
    for (; cls; cls = static_cast<const Class*>(cls->super))
        if (cls == from) return true;
    return false;
}

// Which functions can a call by name on an object of class `on` run?
std::vector<const Function*> targets(const Virtual& call, const std::unordered_set<const Class*>& seen, const ByName& functions) {
    std::vector<const Function*> out;
    const auto found = functions.find(name_key(call.name));
    if (found == functions.end()) return out;
    const Class* nearest = nullptr;  // the first class above `on` that has it
    for (const auto* cls = call.on; cls && !nearest; cls = static_cast<const Class*>(cls->super))
        for (const auto* fn : found->second)
            if (fn->outer == cls) nearest = cls;
    for (const auto* fn : found->second) {
        const auto* owner = Survey::owner_class(fn);
        if (!owner || !seen.count(owner)) continue;
        const bool in_state = fn->outer != owner;
        if (!call.on || (derives(owner, call.on) && owner != call.on) || owner == nearest || (in_state && derives(call.on, owner)))
            out.push_back(fn);
    }
    return out;
}

void print_calls(Survey& survey, const std::string& chapter, const std::vector<const Struct*>& visited,
                 const std::unordered_set<const Class*>& seen, const ByName& functions);
}  // namespace

int main(int argc, char** argv) {
    const bool calls_too = argc == 5 && std::string(argv[4]) == "calls";
    if (argc != 4 && !calls_too) {
        std::fprintf(stderr, "usage: me_gaps <data root> <ALC3 dir> <classes.tsv> [calls]\n");
        return 2;
    }
    MeRuntime runtime;
    if (!runtime.boot(argv[1], "INT", [](const auto&) {}, MeRuntime::Use::PrepareWorld)) return 1;
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(argv[2], why)) {  // registers the natives of the game
        std::fprintf(stderr, "%s\n", why.c_str());
        return 1;
    }
    // A story chapter has these too (sp01::Session::prepare).
    const auto streaming = register_streaming(*runtime.vm, session.world, [](const std::string&, std::string*) { return std::unique_ptr<Package>{}; }, false);
    const auto& lk = runtime.linker;
    Survey survey{*runtime.vm, lk, {}};

    std::unordered_map<std::string, const Class*> by_name;
    std::unordered_map<uint64_t, std::vector<const Function*>> functions;
    for (const auto* object : lk.objects()) {
        if (const auto* cls = dynamic_cast<const Class*>(object)) by_name.emplace(names().str(cls->name), cls);
        if (const auto* fn = dynamic_cast<const Function*>(object)) functions[name_key(fn->name)].push_back(fn);
    }
    std::map<std::string, std::vector<std::pair<std::string, int>>> chapters;
    std::ifstream in(argv[3]);
    for (std::string line; std::getline(in, line);) {
        std::istringstream row(line);
        std::string chapter, cls;
        int count = 0;
        if (row >> chapter >> cls >> count) chapters[chapter].push_back({cls, count});
    }
    for (const auto& [chapter, placed] : chapters) {
        std::vector<const Class*> todo;
        for (const char* always : {"TdSPStoryGame", "TdPlayerController", "TdPlayerPawn", "TdSPHUD"})
            if (by_name.count(always)) todo.push_back(by_name[always]);
        for (const auto& [name, count] : placed) {
            const auto found = by_name.find(name);
            if (found == by_name.end()) continue;
            todo.push_back(found->second);
            if (name.rfind("Seq", 0) && name.rfind("Td", 0)) continue;
            bool action = false, scripted = false;
            for (const Struct* s = found->second; s; s = s->super) {
                const auto parent = names().str(s->name);
                action |= parent == "SequenceAction" || parent == "SequenceCondition";
                if (parent == "SequenceAction" || parent == "SequenceCondition" || parent == "SequenceOp") break;
                const auto& own = static_cast<const Class*>(s)->funcs;
                scripted |= own.count(name_key(names().make("Activated"))) != 0;
            }
            if (action)
                std::printf("action\t%s\t%s\t%d\t%d\n", chapter.c_str(), found->second->path().c_str(), count,
                            int(scripted));
        }
        std::unordered_set<const Class*> seen;
        std::map<std::string, std::set<std::string>> missing, used;
        std::vector<const Struct*> visited;
        while (!todo.empty()) {
            const auto* cls = todo.back();
            todo.pop_back();
            if (!seen.insert(cls).second) continue;
            if (cls->super) todo.push_back(static_cast<const Class*>(cls->super));
            if (cls->cdo) default_classes(cls, cls->cdo->props, todo);
            auto visit = [&](const Struct* node) {
                const auto& calls = survey.of(node);
                visited.push_back(node);
                for (const auto* fn : calls.missing) missing[fn->path()].insert(node->path());
                for (const auto* fn : calls.present) used[fn->path()].insert(node->path());
                todo.insert(todo.end(), calls.named.begin(), calls.named.end());
                // The receiver is unknown. Count a name only when no function of that name works.
                for (const auto name : calls.by_name) {
                    const auto found = functions.find(name_key(name));
                    if (found == functions.end()) continue;
                    bool all = true;
                    for (const auto* fn : found->second) all &= survey.absent(fn);
                    if (all) missing[found->second.front()->path()].insert(node->path());
                    for (const auto* fn : found->second)
                        if (Survey::native(fn) && !survey.absent(fn)) used[fn->path()].insert(node->path());
                }
            };
            for (const auto* object = cls->children; object; object = object->next) {
                if (const auto* fn = dynamic_cast<const Function*>(object)) visit(fn);
                if (const auto* state = dynamic_cast<const State*>(object); state && !dynamic_cast<const Class*>(object)) {
                    visit(state);
                    for (const auto* child = state->children; child; child = child->next)
                        if (const auto* fn = dynamic_cast<const Function*>(child)) visit(fn);
                }
            }
        }
        if (calls_too) {
            print_calls(survey, chapter, visited, seen, functions);
            std::fprintf(stderr, "%s: %zu classes\n", chapter.c_str(), seen.size());
            continue;
        }
        for (const auto& [native, callers] : missing)
            std::printf("native\t%s\t%s\t%zu\t%s\n", chapter.c_str(), native.c_str(), callers.size(),
                        callers.begin()->c_str());
        for (const auto& [native, callers] : used)
            std::printf("used\t%s\t%s\t%zu\n", chapter.c_str(), native.c_str(), callers.size());
        for (const auto* cls : seen) std::printf("class\t%s\t%s\n", chapter.c_str(), names().str(cls->name).c_str());
        std::fprintf(stderr, "%s: %zu classes\n", chapter.c_str(), seen.size());
    }
    return 0;
}

namespace {
void print_calls(Survey& survey, const std::string& chapter, const std::vector<const Struct*>& visited,
                 const std::unordered_set<const Class*>& seen, const ByName& functions) {
    for (const auto* node : visited) {
        const auto* fn = dynamic_cast<const Function*>(node);
        const auto flags = fn ? fn->func_flags : 0u;
        const auto path = node->path();
        std::printf("node\t%s\t%s\t%s\n", chapter.c_str(), path.c_str(),
                    !fn ? "S" : flags & FUNC_Event ? "E" : flags & FUNC_Exec ? "X" : flags & FUNC_Delegate ? "D" : "-");
        const auto& calls = survey.of(node);
        std::map<std::pair<const Function*, const char*>, int> count;
        for (const auto* target : calls.final) ++count[{target, "final"}];
        for (const auto& call : calls.virtuals)
            for (const auto* target : targets(call, seen, functions)) ++count[{target, call.on ? "type" : "any"}];
        for (const auto& [key, n] : count) {
            std::printf("call\t%s\t%s\t%s\t%d\t%s\t", chapter.c_str(), path.c_str(), key.first->path().c_str(), n, key.second);
            const auto ours = survey.vm.native_of(key.first);
            if (!Survey::native(key.first)) std::printf("script\n");
            else if (!ours) std::printf("none\n");
            else std::printf("%td\n", reinterpret_cast<const char*>(ours) - reinterpret_cast<const char*>(&main));
        }
        std::set<std::string> names_of;
        for (const auto name : calls.constants)
            if (const auto found = functions.find(name_key(name)); found != functions.end())
                for (const auto* target : found->second)
                    if (const auto* owner = Survey::owner_class(target); owner && seen.count(owner)) names_of.insert(target->path());
        for (const auto& name : names_of) std::printf("name\t%s\t%s\t%s\n", chapter.c_str(), path.c_str(), name.c_str());
    }
}
}  // namespace
