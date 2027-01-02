// The reload of the script levels after a death, with and without its shortcuts
// (Linker::HoldNatives, TemplateCopy). Both must leave the same game: every
// object with every value, every animation kept for later, and every tick after.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "core/activation_timing.h"
#include "core/linker.h"
#include "core/me_sp01.h"
#include "core/movement.h"
#include "core/names.h"
#include "core/natives_engine.h"
#include "core/package.h"
#include "core/props.h"
#include "core/scene_binding.h"
#include "core/vm.h"
#include "core/world.h"
#include "test.h"
#include "vita/me_chapter_table.h"
#include "vita/me_sp01_vita.h"
#include "vita/scene_file.h"

using namespace amr;
using namespace amr::vita;

namespace {

struct Hash {
    uint64_t h = 1469598103934665603ull;
    void mix(uint64_t v) {
        h = (h ^ v) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 29;
    }
    void bytes(const void* p, size_t n) {
        const auto* b = static_cast<const uint8_t*>(p);
        for (size_t i = 0; i < n; ++i) mix(b[i]);
        mix(n);
    }
    void name(Name n) {
        const std::string& text = names().text(n.index);
        bytes(text.data(), text.size());
        mix(uint32_t(n.number));
    }
};

// One row per object, in the order in which the walk meets them. A reference is
// the number of its target in that order, so two worlds give the same rows only
// when their objects are linked in the same way.
struct Walk {
    World& w;
    std::unordered_map<const Object*, size_t> number;
    std::vector<Object*> queue;
    uint64_t values = 0;

    size_t ref(Object* o) {
        if (!o) return 0;
        const auto [it, added] = number.try_emplace(o, queue.size() + 1);
        if (added) queue.push_back(o);
        return it->second;
    }
    void value(Hash& h, const Property* p, const uint8_t* v) {
        ++values;
        switch (p->pk) {
        case PropKind::Byte: h.mix(*v); break;
        case PropKind::Int:
        case PropKind::Float: {
            uint32_t x;
            std::memcpy(&x, v, 4);
            h.mix(x);
            break;
        }
        case PropKind::Bool: {
            uint32_t x;
            std::memcpy(&x, v, 4);
            h.mix((x & (p->bool_mask ? p->bool_mask : 1u)) != 0);
            break;
        }
        case PropKind::Name: {
            Name n;
            std::memcpy(&n, v, sizeof n);
            h.name(n);
            break;
        }
        case PropKind::Object:
        case PropKind::Class:
        case PropKind::Component:
        case PropKind::Interface: {
            Object* o;
            std::memcpy(&o, v, sizeof o);
            h.mix(ref(o));
            break;
        }
        case PropKind::Delegate: {
            ScriptDelegate d;
            std::memcpy(&d, v, sizeof d);
            h.mix(ref(d.object));
            h.name(d.function);
            break;
        }
        case PropKind::Str: {
            ScriptArray a;
            std::memcpy(&a, v, sizeof a);
            h.bytes(a.data, size_t(std::max(a.num, 0)));
            break;
        }
        case PropKind::Array: {
            ScriptArray a;
            std::memcpy(&a, v, sizeof a);
            h.mix(uint32_t(a.num));
            const auto* inner = prop_inner(p);
            const int stride = inner ? prop_element_stride(inner) : 0;
            if (stride <= 0) break;
            for (int i = 0; i < a.num; ++i) value(h, inner, static_cast<const uint8_t*>(a.data) + i * stride);
            break;
        }
        case PropKind::Struct:
            if (auto* s = prop_struct_type(p)) all(h, s, v);
            break;
        default: break;
        }
    }
    void all(Hash& h, const Struct* s, const uint8_t* base) {
        for (const auto* p : s->all_props) {
            if (!p || p->offset < 0) continue;
            if (p->header != HeaderProperty::Unlinked && p->header != HeaderProperty::None) continue;
            const int stride = prop_element_stride(p);
            for (int i = 0; i < p->array_dim; ++i) value(h, p, base + p->offset + i * stride);
        }
    }
    uint64_t object(Object* o) {
        Hash h;
        h.mix(uint64_t(o->kind));
        h.name(o->name);
        h.mix(ref(o->outer));
        h.mix(ref(o->cls));
        h.mix(ref(o->archetype));
        if (o->package) h.bytes(o->package->name().data(), o->package->name().size());
        h.mix(uint32_t(o->export_index));
        h.mix(o->id);
        h.mix(o->flags);
        h.mix(o->props ? uint32_t(o->props_size) : 0);
        if (o->props && o->cls && !o->is_field()) all(h, o->cls, o->props);
        if (const auto* s = w.script_state(o)) {
            h.mix(ref(s->state));
            h.mix(ref(s->node));
            h.mix(uint32_t(s->code_offset));
            h.mix(uint32_t(s->latent_id));
            h.mix(s->enabled_lifecycle_probes);
            h.mix(s->disabled_lifecycle_probes);
            for (auto* held : s->latent_objects) h.mix(ref(held));
        }
        return h.h;
    }
};

struct Row {
    std::string what;
    uint64_t hash;
    bool operator==(const Row& o) const { return hash == o.hash && what == o.what; }
};
using Rows = std::vector<Row>;

// The whole world: the objects of the linker, those of the script and what they
// reach, then the native bytes that each package keeps for later.
Rows whole_world(World& w) {
    Walk walk{w, {}, {}};
    for (auto* o : w.linker().objects()) walk.ref(o);
    w.vm().visit_created([&](const Object& o) { walk.ref(const_cast<Object*>(&o)); });
    for (auto* a : w.actors()) walk.ref(a);
    Rows rows;
    for (size_t i = 0; i < walk.queue.size(); ++i) rows.push_back({walk.queue[i]->path(), walk.object(walk.queue[i])});
    const size_t objects = rows.size();
    size_t kept = 0;
    for (const auto& p : w.linker().packages()) {
        for (size_t i = 0; i < p->exports().size(); ++i)
            if (const auto bytes = p->retained_native_export_bytes(i)) {
                rows.push_back({"kept " + p->name() + " " + std::to_string(i), bytes});
                ++kept;
            }
        rows.push_back({"kept in all " + p->name(), p->memory().retained_native});
    }
    std::printf("    %zu objects, %llu values, %zu kept assets\n", objects, (unsigned long long)walk.values, kept);
    return rows;
}

// The actors and all that they reach, without paths: cheap enough for each tick.
Row actors_now(World& w, int tick) {
    Walk walk{w, {}, {}};
    for (auto* a : w.actors()) walk.ref(a);
    Hash h;
    for (size_t i = 0; i < walk.queue.size(); ++i) h.mix(walk.object(walk.queue[i]));
    return {"tick " + std::to_string(tick), h.h};
}

size_t differences(const Rows& a, const Rows& b, const std::string& when) {
    size_t count = a.size() > b.size() ? a.size() - b.size() : b.size() - a.size();
    for (size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
        if (a[i] == b[i]) continue;
        if (++count <= 12)
            std::printf("    %s: %s %016llx, was %s %016llx\n", when.c_str(), b[i].what.c_str(),
                        (unsigned long long)b[i].hash, a[i].what.c_str(), (unsigned long long)a[i].hash);
    }
    return count;
}

// One Flight session from a checkpoint, and what it was at each respawn.
struct Play {
    Sp01VitaSession session;
    std::vector<Rows> worlds;  // two for each respawn: at once, then 30 ticks later
    Rows ticks;
    std::vector<uint64_t> card;  // bytes read in the tick of each respawn
    int now = 0;

    Play(const char* point, bool as_before, const std::function<void(Play&)>& before_swap = {}) {
        natives_reread = restore_slow = as_before;
        core_natives_seed(20081111);
        Sp01VitaOptions opt;
        opt.chapter = "SP01b";
        opt.language = "FRA";
        opt.root = std::getenv("ME_SP01_DATA");
        opt.stage = std::getenv("ME_FLIGHT_STAGE");
        std::string why;
        if (!session.boot(opt, why) || !session.start(why) || !session.advance_to_playable_start(why) ||
            !session.resume_checkpoint(point, why)) throw std::runtime_error(std::string(point) + ": " + why);
        if (before_swap) before_swap(*this);
        swap_zone();
    }
    ~Play() { natives_reread = restore_slow = false; }

    World& w() { return session.story().scene.world; }
    Object* pc() { return w().local_player()->controller(); }
    Object* pawn() { return w().get_object(pc(), "Pawn"); }
    void swap_zone() {
        if (!session.pending_zone_swap()) return;
        const int zone = session.target_zone_index();
        std::vector<SceneBinding> bindings;
        std::string why;
        if (!load_scene_bindings(session.zone_scene_path(zone), &bindings, &why) ||
            !session.commit_zone_swap(zone, SceneBindingPlan(bindings), why)) throw std::runtime_error(why);
    }
    void tick() {
        PadSample pad{};
        pad.dt = 1.f / 30;
        if (!session.tick_pad(pad)) throw std::runtime_error("the game stopped at tick " + std::to_string(now));
        swap_zone();
        ++now;
    }
    void run(int count) { while (count-- > 0) tick(); }
    // From the blow to the next life. Returns the ticks in between.
    int respawn(Object* victim, const std::function<void(int)>& each = {}) {
        for (int i = 1; i <= 900; ++i) {  // the gunner of a helicopter can need 18 s for her
            const auto before = package_disk_bytes();
            tick();
            if (each) each(i);
            if (!pawn() || pawn() == victim) continue;
            card.push_back(package_disk_bytes() - before);
            worlds.push_back(whole_world(w()));
            for (int t = 0; t < 30; ++t) {
                tick();
                ticks.push_back(actors_now(w(), now));
            }
            worlds.push_back(whole_world(w()));
            return i;
        }
        throw std::runtime_error("no respawn");
    }
    int die(const std::function<void(int)>& each = {}) {
        auto* victim = pawn();
        CHECK(w().event(victim, "Suicide"));
        return respawn(victim, each);
    }
    // Every byte kept for later is the one of the file of its level.
    void check_kept_bytes() {
        size_t count = 0, bytes = 0;
        for (const auto& p : w().linker().packages()) {
            std::unique_ptr<Package> file;
            for (size_t i = 0; i < p->exports().size(); ++i) {
                if (!p->retained_native_export_bytes(i)) continue;
                std::string why;
                if (!file && !(file = Package::load_file(p->source_path(), Package::Mode::kStream, &why)))
                    throw std::runtime_error(p->source_path() + ": " + why);
                std::vector<uint8_t> kept;
                size_t prefix = 0;
                if (!p->read_native_export(i, kept, &why, &prefix)) throw std::runtime_error(why);
                std::vector<uint8_t> stored(kept.size());
                const auto& entry = file->exports().at(i);
                CHECK_EQ(prefix + kept.size(), size_t(entry.serial_size));
                CHECK(file->read_range(uint64_t(entry.serial_offset) + prefix, stored.data(), stored.size()));
                CHECK(kept == stored);
                ++count;
                bytes += kept.size();
            }
        }
        std::printf("    %zu kept assets, %zu bytes, are those of the files\n", count, bytes);
        CHECK(count > 0);
    }
};

int health(World& w, Object* pawn) {
    int32_t value = 0;
    if (auto* p = w.prop_of(pawn, "Health")) std::memcpy(&value, pawn->props + p->offset, sizeof value);
    return value;
}

bool have_flight() {
    if (std::getenv("ME_SP01_DATA") && std::getenv("ME_FLIGHT_STAGE")) return true;
    amrtest::skip("needs ME_SP01_DATA and ME_FLIGHT_STAGE");
    return false;
}

// The same play with the reload as before and as now.
void same_life(const char* point, const std::function<void(Play&)>& play, bool saves_reads = true) {
    if (!have_flight()) return;
    std::vector<Rows> worlds;
    Rows ticks;
    std::vector<uint64_t> card;
    {
        Play before(point, true);
        play(before);
        worlds = std::move(before.worlds);
        ticks = std::move(before.ticks);
        card = std::move(before.card);
    }
    Play after(point, false);
    play(after);
    CHECK(!worlds.empty());
    CHECK_EQ(after.worlds.size(), worlds.size());
    for (size_t i = 0; i < std::min(worlds.size(), after.worlds.size()); ++i)
        CHECK_EQ(differences(worlds[i], after.worlds[i], "world " + std::to_string(i)), size_t(0));
    CHECK_EQ(differences(ticks, after.ticks, "actors"), size_t(0));
    for (size_t i = 0; i < std::min(card.size(), after.card.size()); ++i) {
        std::printf("    respawn %zu reads %llu bytes, %llu before\n", i, (unsigned long long)after.card[i],
                    (unsigned long long)card[i]);
        if (saves_reads) CHECK(after.card[i] < card[i]);
    }
    after.check_kept_bytes();
}

void two_deaths(Play& play) {
    play.run(60);
    std::printf("    %d ticks to the respawn\n", play.die());
    std::printf("    %d ticks to the respawn\n", play.die());
}

}  // namespace

// Two runs with the same settings give the same rows. Without this the cases
// below could fail for another reason, or a random row could hide a fault.
TEST(me_respawn_reload_compare_is_stable) {
    if (!have_flight()) return;
    std::vector<Rows> worlds[2];
    Rows ticks[2];
    for (int i = 0; i < 2; ++i) {
        Play play("Office_AfterCS", true);
        play.run(60);
        play.die();
        worlds[i] = std::move(play.worlds);
        ticks[i] = std::move(play.ticks);
    }
    for (size_t i = 0; i < 2; ++i) CHECK_EQ(differences(worlds[0][i], worlds[1][i], "world"), size_t(0));
    CHECK_EQ(differences(ticks[0], ticks[1], "actors"), size_t(0));
    // The rows do see a change: the player moves between the two worlds.
    CHECK(!(worlds[0][0] == worlds[0][1]));
}

TEST(me_respawn_reload_office) { same_life("Office_AfterCS", two_deaths); }
TEST(me_respawn_reload_chase) { same_life("Chase_SoftLanding", two_deaths); }
TEST(me_respawn_reload_avenue) { same_life("Avenue", two_deaths); }

// The same death with the checkpoint barrier drained in one call or in
// presentation frames. Count work as well as time: the clock is noisy on CI.
void compare_reload_peak(const char* point) {
    Rows expected[3];
    for (bool sliced : {false, true}) {
        Play play(point, false);
        play.run(60);
        auto& story = play.session.story();
        auto& stream = *story.streaming;
        const auto checkpoint = story.active_checkpoint();
        if (sliced && !stream.sliced()) {
            std::map<std::string, std::string> files;
            for (const auto& pkg : play.w().linker().packages())
                if (stream.has_level(pkg->name())) files.emplace(pkg->name(), pkg->source_path());
            CHECK(!files.empty());
            stream.set_package_files(files);
        }
        stream.set_slice_units(sliced ? 8192 : 0);
        stream.set_slice_time(sliced ? 18000 : 0);
        auto* audio = audio_instance(play.w().vm());
        CHECK(audio && audio->ready());
        if (!audio || !audio->ready()) return;
        for (int death = 0; death < 3; ++death) {
            auto* victim = play.pawn();
            CHECK(play.w().event(victim, "Suicide"));
            int held = 0, peak_transfers = 0, transfers = 0, publications = 0;
            int64_t peak_us = 0, total_us = 0;
            for (int i = 0; i < 3000; ++i) {
                const auto frame = play.w().frame();
                const auto samples = audio->mixer().stats().frames;
                const auto before = stream.stats();
                const auto start = std::chrono::steady_clock::now();
                const bool waiting = story.route_waiting();
                play.tick();
                const auto elapsed = std::chrono::steady_clock::now() - start;
                const int count = stream.stats().transferred - before.transferred;
                if (stream.stats().loaded != before.loaded) ++publications;
                if (story.world_held() || count) {
                    const auto us = std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count();
                    peak_us = std::max<int64_t>(peak_us, us);
                    total_us += us;
                    peak_transfers = std::max(peak_transfers, count);
                    transfers += count;
                }
                if (story.world_held()) {
                    CHECK(waiting);  // VitaRoute::next must not consume input on the first held frame either.
                    CHECK_EQ(play.w().frame(), frame);
                    CHECK_EQ(audio->mixer().stats().frames - samples, 1600u);  // 48 kHz at 30 Hz
                    ++held;
                } else if (play.pawn() && play.pawn() != victim) break;
            }
            std::printf("    %s death=%d sliced=%d held=%d transfers=%d peak_transfers=%d peak_us=%lld total_us=%lld\n",
                        point, death + 1, sliced, held, transfers, peak_transfers, (long long)peak_us, (long long)total_us);
            CHECK(play.pawn() && play.pawn() != victim && play.w().is_live(play.pawn()));
            CHECK(story.active_checkpoint() == checkpoint);
            CHECK(!stream.aborted() && !stream.stats().failed && !stream.stats().tags_failed);
            CHECK(play.w().event_errors().empty() && play.w().script_errors().empty() && play.w().vm().missing_natives().empty());
            CHECK(transfers > 1);
            CHECK_EQ(publications, 1);
            CHECK(sliced ? held > 1 && peak_transfers == 1 : !held && peak_transfers > 1);
            const auto now = whole_world(play.w());
            if (!sliced) expected[death] = now;
            else CHECK_EQ(differences(expected[death], now, point), size_t(0));
        }
    }
}

TEST(me_respawn_reload_peak_and_checkpoint) {
    if (!have_flight()) return;
    for (const auto* point : {"Office_AfterCS", "Chase_SoftLanding", "Avenue"}) compare_reload_peak(point);
}

TEST(me_campaign_cranes_departure_keeps_the_level_until_the_last_check) {
    namespace fs = std::filesystem;
    using namespace amr::campaign;
    const auto* data = std::getenv("ME_SP01_DATA");
    const auto* plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const auto* table = std::getenv("ME_STORY_TABLE");
    if (!data || !plain || !table || !fs::exists(fs::path(plain) / "Cranes_p.upk"))
        return amrtest::skip("requires ME_STORY_TABLE, ME_SP01_DATA and ME_CAMPAIGN_PLAIN with Cranes");
    std::ifstream rows(table);
    add_chapters(rows);
    const auto* chapter = chapter_for_map("Cranes_p");
    if (!chapter) return amrtest::skip("needs the SP03 table");
    for (const auto& name : {std::string("Cranes_Off_Spt"), std::string("Cranes_Roof_Spt")}) {
        const auto zone = std::find_if(chapter->zones.begin(), chapter->zones.end(), [&](const Levels& levels) {
            return std::find(levels.begin(), levels.end(), name) != levels.end();
        });
        CHECK(zone != chapter->zones.end());
        if (zone == chapter->zones.end()) return;
        const auto leave = [&](bool timed) {
            MeRuntime rt;
            sp01::boot(rt, data, plain, *zone, "INT");
            auto& lk = rt.linker;
            World world(lk, *rt.vm);
            std::string why;
            if (!world.adopt_levels(*zone, &why)) throw std::runtime_error(why);
            Streaming stream(lk, *rt.vm, world);
            if (!stream.initialize(*zone, &why)) throw std::runtime_error(why);
            stream.set_stock_kismet_actions(true);
            const auto ignore = [](const Levels&) {};
            stream.set_arrival_hooks({ignore, ignore, ignore});
            const auto file = (fs::path(plain) / (name + ".upk")).string();
            stream.set_package_files({{name, file}});
            stream.set_slice_units(8192);
            const unsigned slice_us = timed ? 18000 : 0;
            stream.set_slice_time(slice_us);
            const Levels leaving{name};
            const Streaming::Only only(stream, leaving);
            int tick = 0;
            std::vector<std::pair<std::vector<uint32_t>, Levels>> results;
            std::vector<Rows> snapshots;
            for (int cycle = 0; cycle <= 50; ++cycle) {
                // In the extra cycle, force a yield and request the same level
                // again while its old slot table is still live.
                const bool interrupt = timed && cycle == 50;
                if (interrupt) stream.set_slice_units(1);
                const auto revision = lk.binding_revision();
                CHECK(stream.level_visible(name) && stream.release_request(name));
                unsigned paused = 0, early = 0;
                uint64_t peak = 0, total = 0;
                for (int step = 0; stream.level_loaded(name) && step < 2048; ++step) {
                    const auto begin = activation_clock();
                    stream.tick(++tick);
                    const auto elapsed = activation_clock() - begin;
                    peak = std::max(peak, elapsed);
                    total += elapsed;
                    if (stream.checking_departure()) {
                        CHECK(stream.level_loaded(name) && !lk.package_detached(name));
                        CHECK_EQ(lk.binding_revision(), revision);
                        if (interrupt && !paused) {
                            CHECK(stream.request(name, true));
                            stream.set_slice_units(8192);
                        }
                        // The slice is real time: a busy PC can hold the process past its
                        // end, and then the pause is right. Before that end it is a fault.
                        if (!timed || elapsed < slice_us) ++early;
                        ++paused;
                    }
                }
                if (!cycle) {
                    std::printf("    %s timed=%d paused=%u peak_us=%llu total_us=%llu\n", name.c_str(), timed,
                                paused, (unsigned long long)peak, (unsigned long long)total);
                    for (const auto& line : stream.activation_report())
                        if (line.find("stream dependencies ") == 0) std::printf("    %s\n", line.c_str());
                }
                if (interrupt) CHECK(paused > 0);
                else if (lk.collector() != Collector::Check) CHECK_EQ(early, 0u);
                CHECK(!stream.level_loaded(name) && lk.package_detached(name));
                CHECK(!stream.checking_departure() && lk.reclaim(UINT64_MAX) && !lk.departed_objects());
                Levels held;
                for (size_t i = 0; i < lk.packages().size(); ++i)
                    if (lk.package_has_metadata_dependency(i)) held.push_back(lk.packages()[i]->name());
                CHECK(!lk.freed_slots().slots.empty());
                results.emplace_back(lk.freed_slots().slots, held);
                if (cycle == 0 || cycle == 49) snapshots.push_back(whole_world(world));
                if (interrupt) CHECK(stream.state().wants_loaded(name));
                else CHECK(stream.request(name, true));
                for (int step = 0; !stream.level_visible(name) && step < 3000; ++step) stream.tick(++tick);
                CHECK(stream.level_visible(name) && !lk.package_detached(name));
                CHECK(!stream.aborted() && !stream.stats().failed && !stream.stats().tags_failed);
                CHECK(world.event_errors().empty() && world.script_errors().empty() && rt.vm->missing_natives().empty());
                CHECK_EQ(lk.missed_references(), 0u);
                if (cycle == 0 || cycle >= 49) snapshots.push_back(whole_world(world));
            }
            // The cached bound must notice a new reference between two
            // permanent packages too. Neither endpoint has kMayLeave.
            if (timed) {
                Linker::FieldDetach split;
                if (!lk.preflight_field_detach(name, split, &why) || split.pinned.empty())
                    throw std::runtime_error("missing retained exports " + why);
                const auto scan = [&](bool indexed) {
                    Linker::DependencyScan walk;
                    walk.begin(lk, *(*split.pinned.begin())->package, split.pinned);
                    CHECK(walk.step(lk, SIZE_MAX, 0, indexed));
                    return walk.providers;
                };
                const auto original = scan(false);
                CHECK(scan(true) == original);
                auto* actor = lk.find_class("Engine.Actor");
                auto target = std::find_if(lk.objects().begin(), lk.objects().end(), [&](Object* o) {
                    return o && o->package && !(o->lifetime & kMayLeave) &&
                           o->is_field() && !original.count(o->package);
                });
                CHECK(actor && actor->cdo && target != lk.objects().end());
                if (actor && actor->cdo && target != lk.objects().end()) {
                    auto* saved = actor->cdo->archetype;
                    actor->cdo->archetype = *target;
                    note_reference(actor->cdo, *target);
                    const auto changed = scan(true);
                    CHECK(changed.count((*target)->package));
                    CHECK(changed == scan(false));
                    actor->cdo->archetype = saved;
                    note_reference(actor->cdo, saved);
                    CHECK(scan(true) == original);
                }
            }
            return std::make_pair(std::move(results), std::move(snapshots));
        };
        const auto immediate = leave(false);
        const auto timed = leave(true);
        CHECK(timed.first == immediate.first);
        CHECK_EQ(timed.second.size(), immediate.second.size());
        for (size_t i = 0; i < std::min(timed.second.size(), immediate.second.size()); ++i)
            CHECK_EQ(differences(immediate.second[i], timed.second[i], name), size_t(0));
    }
}

// Falls take another way to the respawn, and leave less time before it.
void fall(Play& play, int wait, bool deep, const std::function<Vec3(Vec3)>& from) {
    play.run(wait);
    auto& w = play.w();
    auto* pawn = play.pawn();
    pawn_set_slide_base(w, pawn, nullptr, {0, 0, 1});
    w.set_bool(pawn, "bJustTeleported", true);
    w.set_vec(pawn, "Location", from(w.get_vec(pawn, "Location")));
    w.set_vec(pawn, "Velocity", {});
    w.set_vec(pawn, "Acceleration", {});
    int uncontrolled = -1, dead = -1;
    const int all = play.respawn(pawn, [&](int i) {
        if (play.pawn() != pawn) return;
        if (uncontrolled < 0 && w.get_byte(pawn, "MovementState") == 72) uncontrolled = i;
        if (dead < 0 && health(w, pawn) <= 0) dead = i;
    });
    std::printf("    fall: uncontrolled at tick %d, dead at %d, respawn at %d: %.2f s of dying\n", uncontrolled, dead,
                all, (all - dead) / 30.);
    CHECK(dead > 0);
    CHECK_EQ(uncontrolled > 0, deep);  // a deep fall is lost before it ends
}

// Off the parapet of the big jump, down to the street. The script levels of
// this zone hold no animation, so the respawn reads as much as before.
TEST(me_respawn_reload_after_a_fall_to_the_street) {
    same_life("after_intro_flight", [](Play& play) {
        fall(play, 240, true, [](Vec3) { return Vec3{9500, 2204, 10900}; });
    }, false);
}

TEST(me_respawn_reload_after_a_fall_on_a_roof) {
    same_life("Chase_SoftLanding", [](Play& play) {
        fall(play, 60, false, [](Vec3 at) { return Vec3{at.x, at.y, at.z + 2500}; });
    });
}

// She dies while the next levels arrive in slices, and they still do when the
// script levels are taken away.
TEST(me_respawn_reload_during_an_arrival) {
    same_life("Chase_SolarPanels", [](Play& play) {
        play.run(60);
        auto& stream = *play.session.story().streaming;
        stream.set_slice_units(1);
        CHECK(stream.request("Escape_St1_Art", true));
        CHECK(stream.request("Escape_St1_Bac", true));
        play.run(3);
        CHECK(!stream.arrivals_idle());
        auto* victim = play.pawn();
        bool busy = false, last = false;
        const int all = play.die([&](int) {
            if (play.pawn() && play.pawn() != victim) return;
            last = !stream.arrivals_idle();
            busy = busy || last;
        });
        std::printf("    %d ticks to the respawn, an arrival under way at the death %d, at the reload %d\n", all, busy,
                    last);
        CHECK(last);
    });
}

// The scene of a zone comes after the game has destroyed one of its movers. The mover is hidden and the zone comes. A
// binding whose actor no package places is still an error of the cook.
TEST(me_zone_swap_after_a_mover_was_destroyed) {
    if (!std::getenv("ME_FLIGHT_STAGE") || !std::getenv("ME_SP01_DATA")) return amrtest::skip("needs ME_FLIGHT_STAGE and ME_SP01_DATA");
    int swaps = 0;
    Play play("Avenue", false, [&](Play& p) {
        CHECK(p.session.pending_zone_swap());
        const int zone = p.session.target_zone_index();
        const auto* stream = &p.session.story().streaming->state();
        std::vector<SceneBinding> rows;
        std::string why;
        if (!load_scene_bindings(p.session.zone_scene_path(zone), &rows, &why)) throw std::runtime_error(why);
        SceneBindingPlan plan(rows);
        const auto before = plan.sync(p.w(), stream);
        size_t at = 0;
        while (at < rows.size() && (rows[at].body() || rows[at].late() || !before[at].resolved)) ++at;
        if (at == rows.size()) throw std::runtime_error("no mover in this zone");
        auto* mover = p.w().linker().find(rows[at].actor);
        // The class of every mover of the game says bNoDelete. Only a level that takes the mark away can lose one.
        CHECK(mover && !p.w().destroy(mover));
        p.w().set_bool(mover, "bNoDelete", false);
        CHECK(p.w().destroy(mover));
        CHECK(!plan.sync(p.w(), stream).at(at).visible);
        std::printf("    destroyed %s\n", rows[at].actor.c_str());

        auto wrong = rows;
        wrong[at].actor += "9";
        SceneBindingPlan unknown(wrong);
        CHECK(!p.session.commit_zone_swap(zone, unknown, why));
        CHECK(why.find("mover binding mismatch") != std::string::npos);
        why.clear();
        CHECK(p.session.commit_zone_swap(zone, plan, why));
        if (!why.empty()) std::printf("    %s\n", why.c_str());
        CHECK_EQ(p.session.target_zone_index(), zone);
        ++swaps;
    });
    CHECK_EQ(swaps, 1);
    play.run(30);
}
