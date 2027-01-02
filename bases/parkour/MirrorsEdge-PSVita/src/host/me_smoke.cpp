// Host-only GOG 41238 acceptance test. No Alice world or native setup.
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/instance.h"
#include "core/vm.h"

using namespace amr;

namespace {

void require(bool condition, const std::string& why) {
    if (!condition) throw std::runtime_error(why);
}

void check_imports(const Linker& lk) {
    std::set<std::string> loaded, shells;
    std::map<std::string, int> by_source;
    for (const auto& p : lk.packages()) loaded.insert(NameTable::lower(p->name()));
    for (const auto& p : lk.packages()) {
        for (size_t i = 0; i < p->imports().size(); ++i) {
            const int index = -int(i) - 1;
            const std::string path = NameTable::lower(p->path_of(index));
            const auto* o = lk.resolve(p.get(), index);
            require(loaded.count(path.substr(0, path.find('.'))), "absent package: " + path);
            require(o && NameTable::lower(o->path()) == path, "wrong import: " + path);
            if (o->synthesized) {
                shells.insert(path);
                ++by_source["shell"];
            } else if (o->package) ++by_source["export"];
            else if (o->kind == ObjKind::Package) ++by_source["package"];
            else if (o->kind == ObjKind::Class && static_cast<const Class*>(o)->intrinsic)
                ++by_source["intrinsic"];
            else throw std::runtime_error("unclassified import: " + path);
        }
    }
    std::printf("imports:");
    for (const auto& pair : by_source) std::printf(" %s=%d", pair.first.c_str(), pair.second);
    std::printf(" unique_shells=%zu\n", shells.size());
    require(shells.size() == 32, "unexpected GOG import shell set size");
}

int32_t invoke(Vm& vm, Object* self, const char* method, int32_t arg = 0) {
    auto* fn = vm.find_function(self, names().make(method));
    require(fn && fn->return_prop && !(fn->func_flags & FUNC_Native), method);
    require(fn->return_prop->size() == 4 && fn->props_size >= 4, fn->path());
    std::vector<uint8_t> frame(size_t(fn->props_size));
    if (arg) {
        auto* p = fn->find_prop(names().make("Damage"));
        require(p && (p->prop_flags & CPF_Parm) && p->pk == PropKind::Int, fn->path());
        std::memcpy(frame.data() + p->offset, &arg, sizeof arg);
    }
    vm.call(self, fn, frame.data());
    int32_t value;
    std::memcpy(&value, frame.data() + fn->return_prop->offset, sizeof value);
    return value;
}

void smoke(Linker& lk) {
    Vm vm(lk);
    vm.register_core_natives();
    auto create = [&](const char* path) {
        auto* cls = lk.find_class(path);
        require(cls && cls->cdo && cls->cdo->props, path);
        return vm.new_object(cls, nullptr, names().make("HostProbe"));
    };
    auto* base = create("TdGame.TdMove");
    auto* jump = create("TdGame.TdMove_Jump");
    auto* wall = create("TdGame.TdMove_WallRun");
    auto* nested = vm.new_object(wall->cls, base, names().make("ChildProbe"));
    auto* package_name = vm.find_function(nested, names().make("GetPackageName"));
    require(package_name && package_name->return_prop &&
            package_name->return_prop->pk == PropKind::Name, "GetPackageName signature");
    std::vector<uint8_t> frame(size_t(package_name->props_size));
    vm.call(nested, package_name, frame.data());
    require(mem_name(frame.data() + package_name->return_prop->offset) == base->name,
            "Core.Object.GetPackageName did not walk Outer");

    // This operator is script in v536 but a native on the console branch.
    auto* mod = vm.find_function(base, names().make("Percent_IntInt"));
    require(mod && mod->return_prop && mod->return_prop->pk == PropKind::Int &&
            !vm.native_of(mod), "Percent_IntInt must dispatch to PC bytecode");
    frame.assign(size_t(mod->props_size), 0);
    auto operand = [&](const char* name, int32_t value) {
        auto* p = mod->find_prop(names().make(name));
        require(p && p->pk == PropKind::Int && (p->prop_flags & CPF_Parm), name);
        std::memcpy(frame.data() + p->offset, &value, sizeof value);
    };
    operand("A", 17);
    operand("B", 5);
    vm.call(base, mod, frame.data());
    require(mem_u32(frame.data() + mod->return_prop->offset) == 2, "PC integer remainder");
    auto* yaw = wall->cls->find_prop(names().make("MinContraintWorld"));
    require(yaw && yaw->pk == PropKind::Int, "missing reflected wall-run constraint");
    for (int32_t sentinel : {173, -941}) {
        std::memcpy(wall->props + yaw->offset, &sentinel, sizeof sentinel);
        require(invoke(vm, wall, "GetMinLookConstrainYaw") == sentinel, "instance read");
        require(invoke(vm, base, "HandleDeath", sentinel) == sentinel, "local read");
        require(!invoke(vm, base, "IsThisMoveStringable") &&
                invoke(vm, jump, "IsThisMoveStringable") &&
                invoke(vm, wall, "IsThisMoveStringable"), "move override dispatch");
    }
    std::printf("Core/TdMove VM: %llu calls, %llu steps, %zu Core bindings\n",
                (unsigned long long)vm.stats().calls, (unsigned long long)vm.stats().steps,
                vm.native_count());
}

}  // namespace

int main(int argc, char** argv) try {
    if (argc != 2) {
        std::fprintf(stderr, "usage: me_smoke <expanded package directory>\n");
        return 2;
    }
    Linker lk;
    for (const char* name : {"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame"}) {
        std::string err;
        auto p = Package::load_file(std::string(argv[1]) + "/" + name + ".upk", &err);
        require(p && p->summary().is_me(), std::string(name) + ": " + err);
        lk.add_package(std::move(p));
    }
    require(lk.link(), "link failed");
    const auto& s = lk.stats();
    if (!lk.errors().empty()) throw std::runtime_error(lk.errors().front());
    require(!s.imports_unresolved && !s.fields_failed && !s.scripts_failed &&
            s.scripts_ok == 11816 && s.script_bytes_mem == 1061666, "incomplete script closure");
    check_imports(lk);
    InstanceStats st;
    instantiate_all(lk, &st);
    std::printf("instances: %d, CDOs: %d, tags: %d, skipped intrinsic/unlinked: %d\n",
                st.objects, st.cdos, st.tags_parsed, st.skipped_class);
    require(st.cdos == s.classes && st.tags_parsed == 233003 && !st.failures &&
            !st.tags_failed && !st.size_mismatch && !st.unknown_props && st.errors.empty(),
            "unexpected instance layout");
    smoke(lk);
    return 0;
} catch (const VmError& e) {
    std::fprintf(stderr, "VM: %s\n", e.message.c_str());
    return 1;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
