#include "core/ui/shelf.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

#include "core/activation_timing.h"
#include "core/instance.h"
#include "core/package.h"
#include "core/props.h"

namespace amr::ui {

bool menu_shelf = std::getenv("ME_MENU_SHELF") != nullptr;
bool scenes_checked = std::getenv("ME_SCENES_CHECK") != nullptr;

LoanCount last_loan;

namespace {

void give_back(Object* o) {
    struct_destroy(o->cls, o->props);
    std::free(o->props);
    o->props = nullptr;
    o->props_size = 0;
}

// Opens the packages of these objects, builds the objects, and lets the packages rest again.
bool build(Linker& linker, const std::vector<Object*>& objects, std::string& why) {
    std::unordered_set<Package*> woken;
    for (auto* o : objects) woken.insert(o->package);
    bool done = true;
    for (auto* package : woken)
        if (!package->wake()) done = false, why = "cannot read " + package->source_path() + " again";
    InstanceStats stats;
    if (done && !build_again(linker, objects, &stats)) {
        done = false;
        why = stats.errors.empty() ? "a widget was not built" : stats.errors.front();
    }
    for (auto* package : woken) package->rest();
    return done;
}

struct Values {
    uint8_t* props;
    int32_t size;
};

std::string difference(const Object* o, const Values& before) {
    if (!o->props || o->props_size != before.size) return "its size";
    for (const auto* p : o->cls->all_props)
        for (int32_t i = 0; i < std::max(p->array_dim, 1); ++i) {
            const auto at = p->offset + i * prop_element_stride(p);
            if (!prop_identical_elem(p, o->props + at, before.props + at)) return names().str(p->name);
        }
    return {};
}

void check(Linker& linker, const std::vector<Object*>& shelved, const std::vector<Values>& before) {
    std::string why;
    if (!build(linker, shelved, why)) throw std::logic_error("ME_SCENES_CHECK: " + why);
    size_t wrong = 0;
    for (size_t i = 0; i < shelved.size(); ++i) {
        auto* o = shelved[i];
        if (const auto what = difference(o, before[i]); !what.empty() && ++wrong <= 10)
            std::fprintf(stderr, "ME_SCENES_CHECK: %s: %s\n", o->path().c_str(), what.c_str());
        struct_destroy(o->cls, before[i].props);
        std::free(before[i].props);
        give_back(o);
    }
    std::fprintf(stderr, "ME_SCENES_CHECK: %u objects, %u differ\n", unsigned(shelved.size()), unsigned(wrong));
}

}  // namespace

ShelfCount shelve_scenes(Linker& linker) {
    ShelfCount count;
    const auto* scene_type = linker.find_class("Engine.UIScene");
    if (!menu_shelf || !scene_type) return count;
    std::unordered_map<const Package*, bool> stays;
    std::unordered_map<Object*, std::vector<Object*>> scenes;
    std::unordered_set<const Object*> models;  // what other objects start from
    for (auto* o : linker.objects()) {
        if (!o || o->is_field()) continue;
        if (o->archetype) models.insert(o->archetype);
        if (!o->props || !o->package || o->synthesized || o->export_index < 0) continue;
        Object* scene = nullptr;
        for (auto* outer = o->outer; outer; outer = outer->outer) {
            if (outer->flags & RF_ClassDefaultObject) {
                scene = nullptr;
                break;
            }
            if (outer->is_a(scene_type)) scene = outer;
        }
        if (!scene) continue;
        const auto [it, fresh] = stays.try_emplace(o->package, false);
        if (fresh) it->second = o->package->mode() == Package::Mode::kStream && !linker.can_unload_package(o->package->name());
        if (it->second) scenes[scene].push_back(o);
    }
    std::vector<Object*> shelved;
    std::vector<Values> before;
    std::unordered_set<Package*> packages;
    for (const auto& [scene, objects] : scenes) {
        ++count.scenes;
        for (auto* o : objects) {
            if (models.count(o)) continue;
            ++count.objects;
            count.bytes += size_t(o->props_size);
            packages.insert(o->package);
            if (scenes_checked) {
                before.push_back({o->props, o->props_size});
                o->props = nullptr;
                o->props_size = 0;
                shelved.push_back(o);
            } else give_back(o);
        }
    }
    for (auto* package : packages) package->rest();
    if (scenes_checked && !shelved.empty()) check(linker, shelved, before);
    return count;
}

void SkinShelf::put_away(Linker& linker, bool (*ours)(const std::string&)) {
    if (away_ || !menu_shelf) return;
    if (!known_) {
        std::unordered_set<const Package*> packages;
        for (const auto& package : linker.packages())
            if (package->mode() == Package::Mode::kStream && ours(package->name())) packages.insert(package.get());
        std::unordered_set<const Object*> models;  // what the objects of the game start from
        for (auto* o : linker.objects())
            if (o && !o->is_field() && o->archetype && !packages.count(o->package)) models.insert(o->archetype);
        for (auto* o : linker.objects())
            if (o && o->kind == ObjKind::Object && o->props && o->package && !o->synthesized && o->export_index >= 0 &&
                packages.count(o->package) && !(o->flags & RF_ClassDefaultObject) && !models.count(o))
                objects_.push_back(o);
        known_ = true;
        if (scenes_checked && !objects_.empty()) {
            std::vector<Values> before;
            for (auto* o : objects_) {
                before.push_back({o->props, o->props_size});
                o->props = nullptr;
                o->props_size = 0;
            }
            check(linker, objects_, before);
        }
    }
    for (auto* o : objects_)
        if (o->props) give_back(o);
    away_ = !objects_.empty();
}

bool SkinShelf::take_out(Linker& linker, std::string& why) {
    if (!away_) return true;
    const auto begin = activation_clock();
    away_ = false;
    const bool done = build(linker, objects_, why);
    last_loan.objects += objects_.size();
    last_loan.us += activation_clock() - begin;
    return done;
}

SceneLoan::SceneLoan(Vm& vm, const std::vector<Object*>& objects) {
    if (!menu_shelf) return;
    for (auto* o : objects)
        if (!o->props && o->package && !o->synthesized && o->export_index >= 0) built_.push_back(o);
    if (built_.empty()) return;
    const auto begin = activation_clock();
    std::string why;
    if (!build(vm.linker(), built_, why)) vm.log().push_back("interface: " + why);
    last_loan.objects += built_.size();
    last_loan.us += activation_clock() - begin;
}

SceneLoan::~SceneLoan() {
    for (auto* o : built_)
        if (o->props) give_back(o);
}

}  // namespace amr::ui
