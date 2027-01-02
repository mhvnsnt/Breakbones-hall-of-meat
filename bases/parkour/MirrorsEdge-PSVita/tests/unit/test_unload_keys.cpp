// Native tables keyed by an object, component or Linker address must forget
// it before the memory is freed: the next allocation can land at the same
// address and would otherwise inherit the dead entry. Each case frees the key
// through the path the runtime uses, then allocates until the address comes
// back and checks the new owner starts clean.
#include <algorithm>
#include <new>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <unordered_set>
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#include <sanitizer/allocator_interface.h>
#define AMR_DETACH_ASAN_HEAP 1
#endif
#endif

#include "core/animtree.h"
#include "core/async_package_loader.h"
#include "core/level_collision.h"
#include "core/me_sp01.h"
#include "core/native_retention.h"
#include "core/streaming.h"
#include "core/natives_kynapse.h"
#include "player_fixture.h"

using namespace amr;

TEST(unload_keys_keeps_childless_defaults_without_a_class_backlink) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    auto* level = f.lk.find_class("Chapter1_L1_P.Level");
    CHECK(level && level->cdo && (level->cdo->flags & RF_ClassDefaultObject));
    if (!level || !level->cdo) return;
    auto* defaults = level->cdo;
    level->cdo = nullptr;
    Linker::FieldDetach split;
    std::string why;
    CHECK(f.lk.preflight_field_detach(level->package->name(), split, &why));
    CHECK(split.pinned.count(defaults) && !split.removable.count(defaults));
    level->cdo = defaults;
}

TEST(unload_keys_rejects_required_actor_before_mutation) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    auto* actor = f.level_pawn_obj();
    auto* cdo = f.lk.find_class("Engine.Pawn")->cdo;
    const auto revision = f.lk.binding_revision();
    const auto generation = linker_generation();
    const auto actors = f.world->actors();
    auto* props = actor->props;
    const auto path = actor->path();
    int calls = 0;
    auto token = f.vm.add_unload_listener([&](const auto&) { ++calls; });
    Linker::FieldDetach split;
    std::string why;
    const auto name = actor->package->name();
    CHECK(f.lk.preflight_field_detach(name, split, &why));
    CHECK(split.removable.count(actor));
    f.world->set_object(cdo, "Owner", actor);
    CHECK(!f.lk.preflight_field_detach(name, split, &why));
    CHECK(why.find(path) != std::string::npos);
    CHECK(!f.lk.collect_detached_package(*f.world, name, &why));
    CHECK(why.find(path) != std::string::npos);
    CHECK_EQ(calls, 0);
    CHECK_EQ(f.lk.binding_revision(), revision);
    CHECK_EQ(linker_generation(), generation);
    CHECK(f.world->actors() == actors && f.lk.find(path) == actor && actor->props == props);
    CHECK(f.world->get_object(cdo, "Owner") == actor && !f.lk.package_detached(name));
    f.vm.remove_unload_listener(token);
}

// Jacknife's sluice valve: a default reaches an actor of a level that stays,
// and a scripted move gave that actor an animation node at run time.
TEST(unload_keys_detaches_past_a_live_actor_of_another_level) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    auto* leaving = f.level_pawn_obj();
    const auto name = leaving->package->name();
    auto* cdo = f.lk.find_class("Engine.Pawn")->cdo;
    auto* used = f.make("Engine.Pawn");
    auto* node = f.vm.new_object(used->cls, used, Name{});
    CHECK(!node->id && node->outer == used);
    f.world->set_object(cdo, "Owner", used);
    f.world->set_object(used, "Owner", node);
    // The node may even point into the level that leaves: that is cleaned.
    f.world->set_object(node, "Owner", leaving);
    Linker::FieldDetach split;
    std::string why;
    CHECK(f.lk.preflight_field_detach(name, split, &why));
    CHECK(split.removable.count(leaving) && !split.pinned.count(leaving));
    // An instance that goes with the leaving level is still refused.
    f.world->set_object(cdo, "Owner", f.vm.new_object(used->cls, leaving, Name{}));
    CHECK(!f.lk.preflight_field_detach(name, split, &why));
    CHECK(why.find(leaving->path()) != std::string::npos);
}

// With the holder list the question about a leaving level is put to its own
// code and to the holders. Each answer must be that of the walk over all code.
TEST(unload_keys_near_walk_answers_like_the_full_walk) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    auto* actor = f.level_pawn_obj();
    const auto name = actor->package->name();
    auto* cdo = f.lk.find_class("Engine.Pawn")->cdo;
    // An asset: no root, does not play, and nothing names it. The defaults of
    // a class without subclasses become one.
    Class* type = nullptr;
    for (auto* o : f.lk.objects()) {
        if (!o || o->kind != ObjKind::Class || o->package == actor->package) continue;
        auto* c = static_cast<Class*>(o);
        bool plays = !c->cdo || !c->cdo->id || !c->cdo->package;
        for (const char* base : {"Engine.Actor", "Engine.Level", "Engine.World", "Engine.SequenceObject"})
            plays = plays || c->cdo->is_a(f.lk.find_class(base));
        const bool used = std::any_of(f.lk.objects().begin(), f.lk.objects().end(), [&](const Object* other) {
            return other && other != c->cdo && (other->archetype == c->cdo || other->outer == c->cdo ||
                (other->kind == ObjKind::Class && static_cast<const Class*>(other)->super == c));
        });
        if (!plays && !used) { type = c; break; }
    }
    CHECK(type != nullptr);
    if (!type) return;
    auto* plain = type->cdo;
    type->cdo = nullptr;
    plain->flags &= ~RF_ClassDefaultObject;
    f.lk.set_collector(Collector::Check);  // tracks a synthetic story too, and compares the walks
    f.lk.index_code({name});
    f.lk.track_departures({name}, f.vm);
    CHECK(f.lk.tracks_departures());
    Linker::FieldDetach split;
    std::string why;
    const auto walks = [&](Collector mode) {
        f.lk.set_collector(mode);
        const auto near = f.lk.stats().near_walks, full = f.lk.stats().metadata_walks;
        const bool free = f.lk.preflight_field_detach(name, split, &why);
        return std::array<int, 3>{int(free), int(f.lk.stats().near_walks - near), int(f.lk.stats().metadata_walks - full)};
    };
    CHECK((walks(Collector::Indexed) == std::array<int, 3>{1, 1, 0}));
    CHECK(split.removable.count(actor));
    CHECK(walks(Collector::Check)[0] == 1);

    // A default is a root wherever it is: the level stays.
    f.world->set_object(cdo, "Owner", actor);
    CHECK((walks(Collector::Indexed) == std::array<int, 3>{0, 1, 0}));
    CHECK(why.find(actor->path()) != std::string::npos);
    CHECK(walks(Collector::Check)[0] == 0);
    f.world->set_object(cdo, "Owner", nullptr);
    CHECK((walks(Collector::Indexed) == std::array<int, 3>{1, 1, 0}));

    // An object that is no root and does not play can be required through
    // others. Only the walk over everything knows.
    auto* archetype = plain->archetype;
    plain->archetype = actor;
    note_reference(plain, actor);
    CHECK((walks(Collector::Indexed) == std::array<int, 3>{1, 2, 1}));
    CHECK(walks(Collector::Check)[0] == 1);
    f.world->set_object(cdo, "Owner", plain);
    CHECK((walks(Collector::Indexed) == std::array<int, 3>{0, 2, 1}));
    CHECK(walks(Collector::Check)[0] == 0);
    f.world->set_object(cdo, "Owner", nullptr);
    plain->archetype = archetype;
    plain->flags |= RF_ClassDefaultObject;
    type->cdo = plain;
}

namespace {
uint64_t live_bytes(const Linker& lk) {
#ifdef AMR_DETACH_ASAN_HEAP
    (void)lk;
    return __sanitizer_get_current_allocated_bytes();
#else
    return lk.memory_report().accounted();
#endif
}

void check_imports(const Linker& lk, bool complete) {
    std::unordered_set<Object*> live(lk.objects().begin(), lk.objects().end());
    for (const auto& pkg : lk.packages()) {
        for (size_t i = 0; i < pkg->imports().size(); ++i) {
            auto* o = lk.resolve(pkg.get(), -int32_t(i) - 1);
            CHECK(o ? live.count(o) != 0 : !complete);
        }
    }
}
}  // namespace

TEST(unload_keys_retail_field_lifetime) {
    const auto* data = std::getenv("ME_SP01_DATA");
    const auto* plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const auto* edge = std::getenv("ME_SP01_STAGE");
    if (!data || !plain || !edge) {
        amrtest::skip("retail detach requires ME_SP01_DATA, ME_CAMPAIGN_PLAIN and ME_SP01_STAGE");
        return;
    }
    struct Case { const char* chapter; int zone; const char* name; size_t fields, held, removed; int cycles; };
    for (auto c : {Case{"SP01b", 3, "Escape_Off_Spt", 2, 663, 13543, 1},
                   Case{"SP01b", 3, "Escape_Off-R1_Spt", 2, 663, 5536, 50},
                   Case{"SP01b", 2, "Escape_Off_Spt", 2, 663, 13543, 1},
                   Case{"SP02", 0, "Stormdrain_All_SPT", 105, 1403, 8305, 1},
                   Case{"SP01a", 0, "Edge_Pt2_Spt", 9, 972, 10333, 1}}) {
        const auto& levels = campaign::chapter_for_id(c.chapter)->zones.at(c.zone);
        MeRuntime rt;
        auto& lk = rt.linker;
        sp01::boot(rt, data, std::string(c.chapter) == "SP01a" ? std::string(edge) + "/plain" : plain,
                   levels, "INT");
        World world(lk, *rt.vm);
        std::string why;
        if (!world.adopt_levels({levels.front(), c.name}, &why)) throw std::runtime_error(why);
        Linker::FieldDetach split;
        if (!lk.preflight_field_detach(c.name, split, &why)) throw std::runtime_error(why);
        CHECK_EQ(split.fields, c.fields);
        CHECK_EQ(split.pinned.size(), c.held);
        CHECK_EQ(split.removable.size(), c.removed);
        auto* pkg = (*split.pinned.begin())->package;
        const auto path = pkg->source_path();
        const auto* name_map = pkg->name_map().data();
        const auto slots = lk.objects().size();
        const auto packages = lk.packages().size();
        const auto actor_class = lk.find_class("Engine.Actor");
        const auto level_class = lk.find_class("Engine.Level");
        auto* first = lk.resolve(pkg, 1);
        auto package_slot = [&](const std::string& name) {
            for (size_t i = 0; i < packages; ++i)
                if (lk.packages()[i]->name() == name) return i;
            throw std::runtime_error("missing package " + name);
        };
        // The weapon class also exists in an earlier boot provider. Use a
        // pinned muzzle flash whose first provider really is the Office map.
        const bool office = pkg->name() == "Escape_Off_Spt";
        const char* effect = "FX_WeaponEffects.Effects.PS_FX_MuzzleFlash1p_4Spread_01";
        Object* original = nullptr;
        Object* fallback = nullptr;
        if (office) {
            original = lk.find(effect);
            CHECK(original && original->package == pkg && split.pinned.count(original));
            if (c.zone == 3) {
                const auto bridge = package_slot("Escape_Off-R1_Spt");
                CHECK(bridge > package_slot(c.name));
                for (auto* o : lk.package_exports(bridge))
                    if (o && o->path() == effect) fallback = o;
                CHECK(fallback && fallback != original);
            }
        }
        const bool has_fx = levels.front() != "Edge_p";
        const std::string fx = "FX_TextureGeneric";
        const auto fx_slot = has_fx ? package_slot(fx) : packages;
        LevelCollisionSourceHashes hashes;
        auto collision_key = [&]() {
            LevelCollisionIdentity identity;
            if (!level_collision_identity(lk, levels.front(), {}, &identity, &why, &hashes, 3))
                throw std::runtime_error(why);
            CHECK(std::find(identity.sources.begin(), identity.sources.end(), fx) == identity.sources.end());
            return identity.key;
        };
        const auto initial_key = collision_key();
        if (has_fx) {
            CHECK(!lk.package_has_fields(fx_slot) && !lk.package_has_metadata_dependency(fx_slot));
            CHECK(lk.can_unload_package(fx));
        }
        auto check_holds = [&]() {
            if (has_fx) {
                CHECK(!lk.package_has_fields(fx_slot) && lk.package_has_metadata_dependency(fx_slot));
                CHECK(!lk.can_unload_package(fx));
            }
            if (fallback) CHECK(!lk.package_has_metadata_dependency(package_slot("Escape_Off-R1_Spt")));
        };
        CHECK(pkg->retain_native_export(0, &why));
        const auto retained = pkg->retained_native_export_bytes(0);
        CHECK(retained > 0);
        if (office && c.zone == 2) pkg->release_bytes();  // receipt must reopen the source
        std::vector<std::pair<uint32_t, Object*>> pinned;
        for (auto* o : split.pinned) pinned.emplace_back(o->id, o);
        std::vector<int32_t> collected;
        for (auto* o : split.removable) collected.push_back(o->export_index + 1);
        std::vector<int32_t> members;
        for (auto* o : world.actors())
            if (o->package == pkg) members.push_back(o->export_index + 1);
        CHECK(!members.empty());
        std::vector<Object*> survivors;
        Property* owner = nullptr;
        if (c.cycles > 1) {
            auto* rifle = static_cast<Class*>(first);
            auto* bot = static_cast<Class*>(lk.resolve(pkg, 3));
            CHECK(rifle->is_field() && bot->is_field() && rifle->cdo && bot->cdo);
            for (auto* cls : {rifle, bot, lk.find_class("Engine.AIController")}) {
                auto* actor = world.spawn(cls, nullptr, {}, {}, {}, nullptr, &why);
                if (!actor) throw std::runtime_error("survivor spawn: " + why);
                survivors.push_back(actor);
            }
            world.associate_spawned_controller(survivors[1], survivors[2]);
            owner = world.prop_of(survivors.front(), "Owner");
            CHECK(owner && lk.object(owner->id) == owner);
            rt.vm->state_of(survivors.front()).stack.push_back({rifle, rifle, -1});
        }
        const size_t actors = world.actors().size();
        uint64_t baseline = 0, peak = 0;
        for (int cycle = 0; cycle < c.cycles; ++cycle) {
            if (!survivors.empty()) {
                auto* target = lk.resolve(pkg, members.front());
                world.set_object(survivors.front(), "Owner", target);
                CHECK(world.get_object(survivors.front(), "Owner") == target);
                auto& frame = rt.vm->state_of(survivors.back());
                frame.latent_id = 0;
                frame.latent = [target](float) { return !target->props; };
            }
            auto revision = lk.binding_revision();
            if (!lk.collect_detached_package(world, c.name, &why)) throw std::runtime_error(why);
            CHECK_EQ(lk.binding_revision(), revision + 1);
            CHECK(lk.package_detached(c.name) && pkg->released());
            if (office) CHECK(lk.find(effect) == fallback);
            check_holds();
            if (!cycle) CHECK(collision_key() == initial_key);
            CHECK_EQ(pkg->retained_native_export_bytes(0), retained);
            CHECK_EQ(world.actors().size(), actors - members.size());
            for (auto index : collected) CHECK(!lk.resolve(pkg, index));
            for (auto [id, o] : pinned) {
                CHECK(lk.object(id) == o && o->package == pkg);
                CHECK(lk.resolve(pkg, o->export_index + 1) == o);
            }
            check_imports(lk, false);
            if (!survivors.empty()) {
                CHECK(!world.get_object(survivors.front(), "Owner"));
                CHECK(!rt.vm->state_of(survivors.back()).latent);
                CHECK(world.tick(1.0f / 30));
                for (auto* o : survivors) {
                    CHECK(world.is_live(o) && lk.object(o->cls->id) == o->cls);
                    CHECK(o->archetype == o->cls->cdo && o->cls->cdo->props);
                    for (auto* p : o->cls->all_props) CHECK(lk.object(p->id) == p);
                }
                CHECK(survivors.front()->cls == first && world.prop_of(survivors.front(), "Owner") == owner);
                CHECK(rt.vm->state_of(survivors.front()).stack.at(0).node == first);
            }
            const auto used = live_bytes(lk);
            if (!cycle) baseline = used;
            peak = std::max(peak, used);
            CHECK(used <= baseline + 1024 * 1024);
            std::vector<Object*> table;
            if (!cycle) {
                auto image = Package::load_file(path, Package::Mode::kWhole, &why);
                auto bytes = image->bytes();
                bytes.back() ^= 1;  // unchanged size, GUID and export headers
                auto changed = Package::load(c.name, std::move(bytes), &why);
                CHECK(changed);
                CHECK(!lk.relink_detached_package(std::move(changed), lk.binding_revision(), &table, &why));
                CHECK(why.find("changed package") != std::string::npos);
                // Simulate an inconsistent prepared table with intact source bytes.
                auto mismatched = Package::load_file(path, Package::Mode::kStream, &why);
                const_cast<ExportEntry&>(mismatched->exports().back()).export_flags ^= 1;
                CHECK(!lk.relink_detached_package(std::move(mismatched), lk.binding_revision(), &table, &why));
                CHECK(why.find("changed package") != std::string::npos);
                CHECK(!lk.relink_detached_package(std::move(image), revision, &table, &why));
                CHECK(lk.package_detached(c.name) && table.empty() && lk.resolve(pkg, 1) == first);
                CHECK_EQ(lk.binding_revision(), revision + 1);
            }
            auto image = Package::load_file(path, Package::Mode::kStream, &why);
            if (!lk.relink_detached_package(std::move(image), lk.binding_revision(), &table, &why))
                throw std::runtime_error(why);
            CHECK_EQ(lk.binding_revision(), revision + 2);
            CHECK_EQ(lk.packages().size(), packages);
            CHECK_EQ(lk.objects().size(), slots);
            CHECK_EQ(table.size(), c.held + c.removed);
            CHECK(!lk.package_detached(c.name) && pkg->name_map().data() == name_map);
            if (office) CHECK(lk.find(effect) == original);
            check_holds();
            if (!cycle) CHECK(collision_key() == initial_key);
            check_imports(lk, true);
            Object* level = nullptr;
            for (size_t i = 0; i < table.size(); ++i) {
                auto* o = table[i];
                CHECK(o && o->package == pkg && o->export_index == int32_t(i));
                if (o->is_a(level_class)) level = o;
            }
            std::vector<Object*> returning;
            for (auto index : members) {
                auto* o = lk.resolve(pkg, index);
                CHECK(o && o->props && o->is_a(actor_class));
                returning.push_back(o);
            }
            CHECK(level);
            CHECK_EQ(world.adopt_streamed_level(level, returning), members.size());
            CHECK_EQ(world.actors().size(), actors);
            CHECK_EQ(std::unordered_set<Object*>(world.actors().begin(), world.actors().end()).size(), actors);
        }
        CHECK(lk.collect_detached_package(world, c.name, &why));
        CHECK(lk.package_detached(c.name) && lk.resolve(pkg, 1) == first);
        CHECK_EQ(world.actors().size(), actors - members.size());
        std::printf("    %s cycles=%d fields=%zu held=%zu collected=%zu detached_bytes=%llu peak=%llu\n",
                    c.name, c.cycles, split.fields, pinned.size(), collected.size(),
                    (unsigned long long)baseline, (unsigned long long)peak);
    }
}

// The console trusts the size and dates of the file that supplied a level.
// Another file, or a file written since, costs a read of the whole package.
TEST(unload_keys_relink_reads_a_changed_source_only) {
    const auto* data = std::getenv("ME_SP01_DATA");
    const auto* plain = std::getenv("ME_CAMPAIGN_PLAIN");
    if (!data || !plain) return amrtest::skip("retail detach requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN");
    const std::string name = "Escape_Off-R1_Spt";
    MeRuntime rt;
    auto& lk = rt.linker;
    const auto& levels = campaign::chapter_for_id("SP01b")->zones.at(3);
    sp01::boot(rt, data, plain, levels, "INT");
    World world(lk, *rt.vm);
    std::string why;
    if (!world.adopt_levels({levels.front(), name}, &why)) throw std::runtime_error(why);
    const Package* pkg = nullptr;
    for (const auto& p : lk.packages()) if (p->name() == name) pkg = p.get();
    CHECK(pkg && pkg->source_version() != FileVersion{});
    const auto original = pkg->source_path();
    const auto size = pkg->file_size();
    auto pattern = (std::filesystem::temp_directory_path() / "amr-relink-XXXXXX").string();
    CHECK(mkdtemp(pattern.data()) != nullptr);
    const std::filesystem::path dir = pattern, copy = dir / (name + ".upk");
    std::filesystem::copy_file(original, copy);

    uint64_t read = 0;
    auto detach = [&]() {
        const auto before = package_disk_bytes();
        const auto walks = lk.stats().metadata_walks;
        Linker::SharedPreflight once(lk);
        CHECK(lk.can_detach(name, &why));
        CHECK(lk.collect_detached_package(world, name, &why));
        CHECK_EQ(lk.stats().metadata_walks, walks + 1);
        CHECK_EQ(package_disk_bytes(), before);
    };
    auto relink = [&](const std::string& path, bool worker = false) {
        std::vector<Object*> table;
        std::unique_ptr<Package> image;
        if (worker) {
            // The sliced reader must preserve the open file's version through
            // name relocation. A missing version makes detach read the UPK.
            AsyncPackageLoader loader("", "");
            CHECK(loader.start_bodies(name, path));
            AsyncPackageLoader::Result read;
            for (int i = 0; i < 1000 && !read.package; ++i) {
                unsigned units = 512;
                if (loader.poll_bodies(name, units, read)) break;
            }
            image = std::move(read.package);
            CHECK(image && image->source_version() == pkg->source_version());
        } else image = Package::load_file(path, Package::Mode::kStream, &why);
        const auto before = package_disk_bytes();
        const bool ok = lk.relink_detached_package(std::move(image), lk.binding_revision(), &table, &why);
        read = package_disk_bytes() - before;
        if (!ok) {
            CHECK(why.find("changed package") != std::string::npos && lk.package_detached(name));
            return false;
        }
        Object* level = nullptr;
        std::vector<Object*> actors;
        for (auto* o : table) {
            if (o->is_a(lk.find_class("Engine.Level"))) level = o;
            if (o->props && o->is_a(lk.find_class("Engine.Actor"))) actors.push_back(o);
        }
        world.adopt_streamed_level(level, actors);
        return true;
    };
    const bool trusted = source_dates_trusted();
    CHECK(!trusted);  // the host always compares
    // Exercise the first departure and return before any hash was cached.
    trust_source_dates(true);
    detach();
    CHECK(relink(original, true));
    CHECK(read < size);
    trust_source_dates(false);
    detach();
    CHECK(relink(original));
    const auto strict = read;
    trust_source_dates(true);
    detach();
    CHECK(relink(original));
    const auto bodies = read;
    CHECK(bodies < size && strict >= 2 * size);
    detach();
    CHECK(relink(copy.string()));  // another file with the same content
    CHECK(read >= size);
    detach();
    CHECK(relink(copy.string()));
    CHECK(read < size);
    detach();
    {
        std::fstream file(copy, std::ios::in | std::ios::out | std::ios::binary);
        file.seekg(-1, std::ios::end);
        const char last = char(file.get());
        file.seekp(-1, std::ios::end);
        file.put(char(last ^ 1));
    }
    CHECK(!relink(copy.string()));  // same path and size, written since
    CHECK(relink(original));
    trust_source_dates(trusted);
    std::printf("    %s size=%llu compared=%llu trusted=%llu\n", name.c_str(), (unsigned long long)size,
                (unsigned long long)strict, (unsigned long long)bodies);
    std::filesystem::remove(copy);
    std::filesystem::remove(dir);
}

namespace {

// The callback-made object of an unload: Streaming::unload_level runs the
// first pass (World::remove_level), Destroyed can create level-owned
// subobjects, and only Vm::unload_objects sees the final set.
struct Unload {
    Fixture& f;
    Object* owner = nullptr;
    ObjectSet first;

    explicit Unload(Fixture& fixture) : f(fixture), owner(fixture.level_pawn_obj()) {
        if (owner) first.insert(owner);
    }
    Object* late(const char* cls, const char* name) {
        f.world->remove_level(first);
        Class* c = f.lk.find_class(cls);
        return c ? f.vm.new_object(c, owner, names().make(name)) : nullptr;
    }
    // Frees the final set and allocates until an object lands on `freed`.
    Object* free_and_reuse(Object* freed, const char* cls) {
        const auto removed = f.vm.unload_objects(first);
        CHECK(removed.count(freed) == 1);
        Class* c = f.lk.find_class(cls);
        for (int i = 0; i < 256; ++i) {
            Object* o = f.vm.new_object(c, nullptr, names().make("Fresh"));
            if (o == freed) return o;
        }
        std::printf("    note: the allocator did not reuse the address; stale-key check only\n");
        return nullptr;
    }
};

}  // namespace

TEST(unload_forgets_pawn_movement_of_objects_made_during_unload) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Unload u(f);
    CHECK(u.owner != nullptr);
    if (!u.owner) return;
    Object* pawn = u.late("Engine.Pawn", "LatePawn");
    CHECK(pawn != nullptr);
    if (!pawn) return;
    set_pawn_native_braking(pawn, true);
    set_pawn_kynapse_rotation(pawn, true);
    set_pawn_use_desired_speed(pawn, true);
    Object* reused = u.free_and_reuse(pawn, "Engine.Pawn");
    const PawnMovementInfo& info = pawn_movement_info(reused ? reused : pawn);
    CHECK(!info.native_braking);
    CHECK(!info.kynapse_rotation);
    CHECK(!info.use_desired_speed);
}

TEST(unload_forgets_kynapse_entities_of_objects_made_during_unload) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Unload u(f);
    CHECK(u.owner != nullptr);
    if (!u.owner) return;
    Object* controller = u.late("Engine.Controller", "LateController");
    CHECK(controller != nullptr);
    if (!controller) return;
    KynapseEntity entity;
    entity.has_brain = true;
    entity.brain.active = true;
    entity.brain.state = 3;
    entity.pawn = u.owner;
    kynapse_cache_entity(controller, entity);
    CHECK(kynapse_entity(controller) != nullptr);
    Object* reused = u.free_and_reuse(controller, "Engine.Controller");
    CHECK(kynapse_entity(reused ? reused : controller) == nullptr);
}

// Two failure modes of the AnimTree tables. A runtime keyed by a component
// freed in the final unload set must not come back for the next object at that
// address. And the decoded cache is keyed by the Linker's address: amr_run
// builds a second Linker for its second run, often at the same address.
TEST(animtree_forgets_runtimes_on_unload_and_its_linker_on_world_teardown) {
    {
        Fixture f;
        CHECK(f.ok);
        if (!f.ok) return;
        Unload u(f);
        CHECK(u.owner != nullptr);
        if (!u.owner) return;
        Object* component = u.late("Engine.TestObject", "LateMesh");
        CHECK(component != nullptr);
        if (!component) return;
        CHECK(animtree_runtime(*f.world, component) != nullptr);
        const size_t before = animtree_runtime_count(*f.world);
        CHECK(before >= 1);
        Object* reused = u.free_and_reuse(component, "Engine.TestObject");
        CHECK_EQ(animtree_runtime_count(*f.world), size_t(0));
        if (reused) {
            CHECK(animtree_runtime(*f.world, reused) != nullptr);
            CHECK_EQ(animtree_runtime_count(*f.world), size_t(1));  // a new runtime, not the dead one
        }
    }

    alignas(Linker) static unsigned char storage[sizeof(Linker)];
    Synth s;
    auto run = [&](bool preload) {
        Linker* lk = new (storage) Linker;
        lk->add_package(Package::load("Engine", s.eng.b.build(), nullptr));
        lk->link();
        InstanceStats inst;
        instantiate_all(*lk, &inst);
        const Linker* cached = nullptr;
        {
            Vm vm(*lk);
            World world(*lk, vm);
            cached = animtree_cache_linker(*lk);
            if (preload) {
                animtree_preload(*lk);
                Object* component = vm.new_object(lk->find_class("Engine.TestObject"), nullptr,
                                                  names().make("RunMesh"));
                CHECK(animtree_runtime(world, component) != nullptr);
                CHECK(animtree_cache_linker(*lk) == lk);
            }
        }
        lk->~Linker();
        return cached;
    };
    run(true);
    // The second Linker occupies the first one's storage.
    CHECK(run(false) == nullptr);
}

namespace {
struct RetentionStreamFixture {
    std::string dir;
    Linker lk;
    Vm vm{lk};
    std::unique_ptr<World> world;
    NativeRetention manifest;
    static constexpr const char* kLate = "LateNativeRoom";
    static constexpr const char* kOutfit = "CH_Alice_Test_SF";

    RetentionStreamFixture() {
        auto pattern = (std::filesystem::temp_directory_path() / "amr-nrm-stream-XXXXXX").string();
        if (const auto* path = mkdtemp(pattern.data())) dir = path;
    }
    ~RetentionStreamFixture() {
        if (!dir.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    }

    std::unique_ptr<Package> load(const std::string& name, std::string* err) {
        return Package::load_file(dir + "/" + name + ".upk", Package::Mode::kStream, err);
    }
    static RetentionPackage group(const Package& p, std::vector<RetentionRow> rows = {}) {
        return {p.file_size(), p.summary().guid, uint32_t(p.exports().size()), std::move(rows)};
    }

    bool setup() {
        if (dir.empty()) return false;
        Synth s;
        const auto core = s.eng.imp("Core", "Class", "Object");
        const auto stream_cls = s.eng.add_class("LevelStreaming", core, {{"PackageName", s.eng.namep}}, {});
        const auto outer = s.eng.new_export(s.eng.arrp, s.world_info, "StreamingLevels");
        const auto inner = s.eng.add_prop(outer, "Inner", s.eng.objp, 0, stream_cls);
        s.eng.write_prop(outer, s.eng.arrp, 0, inner);
        s.eng.append_field(s.world_info, outer);
        const auto mesh_cls = s.eng.add_class("SkeletalMesh", core, {}, {});
        const auto actor_cls = s.eng.add_class("RetentionActor", s.actor,
             {{"MeshRef", s.eng.objp, 0, mesh_cls}}, {{"PreBeginPlay", {}}});
        (void)actor_cls;
        const auto shared = native(s.eng, mesh_cls, "SharedMesh", 11);

        Pkg late, outfit;
        const auto actor = late.imp("Engine", "Class", "RetentionActor");
        const auto mesh = late.imp("Engine", "Class", "SkeletalMesh");
        const auto shared_ref = late.imp("Engine", "SkeletalMesh", "SharedMesh");
        const auto user = late.new_export(actor, 0, "RoomActor");
        auto& body = late.b.body(user);
        body.i32(0);
        late.b.put_name(body, "MeshRef");
        late.b.put_name(body, "ObjectProperty");
        body.i32(4).i32(0).i32(shared_ref);
        late.b.put_name(body, "None");
        const auto selected = native(late, mesh, "LocalMesh", 22);
        native(late, mesh, "NotSelected", 33);
        native(outfit, outfit.imp("Engine", "Class", "SkeletalMesh"), "DressMesh", 44);

        std::string err;
        auto engine = Package::load("Engine", s.eng.b.build(), &err);
        auto map = Package::load("RetentionMap", s.level.b.build(), &err);
        if (!engine || !map || !write(kLate, late.b.build()) || !write(kOutfit, outfit.b.build())) return false;
        auto sub = load(kLate, &err);
        if (!sub) return false;
        manifest.packages.emplace(engine->name(), group(*engine, {{uint32_t(shared - 1), RetainedKind::SkeletalMesh}}));
        manifest.packages.emplace(map->name(), group(*map));
        manifest.packages.emplace(sub->name(), group(*sub, {{uint32_t(selected - 1), RetainedKind::SkeletalMesh}}));
        manifest.level = map->name();
        lk.add_package(std::move(engine));
        lk.add_package(std::move(map));
        if (!lk.link() || !instantiate_all(lk, nullptr)) return false;
        vm.register_core_natives();
        world = std::make_unique<World>(lk, vm);
        if (!world->adopt_levels({manifest.level}, &err)) return false;
        auto* info = world->world_info();
        auto* level = vm.new_object(lk.find_class("Engine.LevelStreaming"), info, names().make("Later"));
        auto* prop = info->cls->find_prop(names().make("StreamingLevels"));
        auto* package_name = level->cls->find_prop(names().make("PackageName"));
        if (!prop || !prop_inner(prop) || !package_name) return false;
        const Name name = names().make(kLate);
        std::memcpy(level->props + package_name->offset, &name, sizeof name);
        auto& arr = *reinterpret_cast<ScriptArray*>(info->props + prop->offset);
        array_resize(arr, 1, prop_element_stride(prop_inner(prop)));
        std::memcpy(arr.data, &level, sizeof level);
        return true;
    }

    static int32_t native(Pkg& p, int32_t cls, const char* name, uint8_t value) {
        const auto e = p.new_export(cls, 0, name);
        auto& body = p.b.body(e);
        body.i32(0);
        p.b.put_name(body, "None");
        for (int i = 0; i < 2048; ++i) body.u8(value);
        return e;
    }
    bool write(const char* name, const std::vector<uint8_t>& bytes) {
        std::ofstream out(dir + "/" + name + ".upk", std::ios::binary);
        return bool(out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    }
    bool init(Streaming& stream, bool async) {
        stream.set_loader([&](const std::string& name, std::string* error) { return load(name, error); });
        if (async) stream.enable_package_worker(dir, "");
        stream.set_release_packages(true);
        stream.set_native_retention(&manifest);
        for (const auto& p : lk.packages()) manifest.stage(lk, *p);
        stream.release_package_bytes();
        std::string error;
        return stream.initialize({manifest.level}, &error);
    }
};

void retention_pre_begin(Vm& vm, Frame& frame, Object* self, uint8_t*) {
    vm.finish(frame);
    CHECK(self && self->package && self->package->released());
    auto* unlisted = vm.linker().find("LateNativeRoom.NotSelected");
    CHECK(unlisted != nullptr);
    if (!unlisted) return;
    std::vector<uint8_t> bytes;
    CHECK(!unlisted->package->read_native_export(size_t(unlisted->export_index), bytes));
}

void check_retained_value(Object* o, uint8_t expected) {
    CHECK(o && o->package && o->package->released());
    if (!o || !o->package) return;
    const auto index = size_t(o->export_index);
    CHECK(o->package->retained_native_export_bytes(index) > 0);
    std::vector<uint8_t> bytes;
    CHECK(o->package->read_native_export(index, bytes));
    CHECK(!bytes.empty() && bytes.back() == expected);
    CHECK_EQ(o->package->retained_native_export_bytes(index), size_t(0));
}
} // namespace

TEST(native_retention_streams_shared_and_local_rows_unloads_and_restages) {
    for (bool async : {false, true}) {
        RetentionStreamFixture f;
        const bool ok = f.setup();
        CHECK(ok);
        if (!ok) return;
        Streaming stream(f.lk, f.vm, *f.world);
        const bool initialized = f.init(stream, async);
        CHECK(initialized);
        if (!initialized) return;
        CHECK(f.vm.register_native("Engine.RetentionActor.PreBeginPlay", retention_pre_begin));
        f.world->begin_play();
        (void)take_native_export_errors();
        for (int cycle = 0; cycle < 2; ++cycle) {
            CHECK(stream.request(f.kLate, true));
            stream.tick(cycle * 2 + 1);
            CHECK(stream.level_loaded(f.kLate));
            auto* actor = f.lk.find("LateNativeRoom.RoomActor");
            CHECK(actor != nullptr);
            if (cycle == 0 && actor)
                check_retained_value(f.world->get_object(actor, "MeshRef"), 11);
            auto* local = f.lk.find("LateNativeRoom.LocalMesh");
            if (cycle == 0) {
                // Leave the selected payload resident when the package is
                // unloaded. The second activation must stage a new copy.
                CHECK(local && local->package && local->package->released());
                if (local && local->package)
                    CHECK(local->package->retained_native_export_bytes(size_t(local->export_index)) > 0);
            } else {
                check_retained_value(local, 22);
            }
            const auto misses = take_native_export_errors();
            CHECK_EQ(misses.size(), size_t(1));
            if (!misses.empty()) CHECK(misses[0].find("NotSelected") != std::string::npos);
            CHECK(stream.release_request(f.kLate));
            stream.tick(cycle * 2 + 2);
            CHECK(!stream.level_loaded(f.kLate));
            CHECK(f.lk.find("LateNativeRoom.LocalMesh") == nullptr);
            CHECK(std::none_of(f.lk.packages().begin(), f.lk.packages().end(),
                  [&](const auto& p) { return p->name() == f.kLate; }));
        }

        // Dynamic outfit packages are outside the level manifest and remain
        // open even after the scenario's startup release barrier.
        CHECK(stream.load_asset_package(f.kOutfit));
        auto* outfit = f.lk.find("CH_Alice_Test_SF.DressMesh");
        CHECK(outfit && outfit->package && !outfit->package->released());
        if (outfit && outfit->package) {
            std::vector<uint8_t> bytes;
            CHECK(outfit->package->read_native_export(size_t(outfit->export_index), bytes));
            CHECK(!bytes.empty() && bytes.back() == 44);
        }
    }
}

TEST(native_retention_rejects_streamed_package_identity_before_publication) {
    for (bool wrong_guid : {false, true}) {
        RetentionStreamFixture f;
        const bool ok = f.setup();
        CHECK(ok);
        if (!ok) return;
        auto& group = f.manifest.packages.at(f.kLate);
        if (wrong_guid) group.guid[0] ^= 1;
        else ++group.size;
        Streaming stream(f.lk, f.vm, *f.world);
        const bool initialized = f.init(stream, wrong_guid);
        CHECK(initialized);
        if (!initialized) return;
        CHECK(stream.request(f.kLate, true));
        stream.tick(1);
        CHECK(stream.any_failed({f.kLate}));
        CHECK(f.lk.find("LateNativeRoom.RoomActor") == nullptr);
        CHECK(std::any_of(stream.log().begin(), stream.log().end(), [](const auto& s) {
            return s.find("unexpected package identity LateNativeRoom") != std::string::npos;
        }));
    }
}
