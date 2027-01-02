#include "world.h"

#include "audio_runtime.h"
#include "departures.h"
#include "kismet.h"
#include "linker.h"
#include "player.h"
#include "props.h"

#include <cstdio>
#include <functional>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace amr {

// The collection of a level only frees what leaves with that level. A spawned
// actor of the persistent level would stay for the whole session once it is
// destroyed: a dead policeman holds 0.7 MB.
//
// The original frees it at its next collection. That one writes None into
// every property that refers to a destroyed actor (0x01131298, arrays
// 0x011313c0, delegates 0x0113165e), so script never keeps one alive. An
// owned part that is not an actor is an ordinary object there: a reference to
// it keeps it, and through Outer also its actor.
//
// With the holder list (departures.h) this reads the listed objects only.
// Without it every object is read.
World::DeadActors World::collect_dead_actors(const std::vector<Object*>& used, const DeadHolder& holder) {
    DeadActors out;
    if (!delete_me_ || !actor_class_ || iterating_me_actors_ || !vm_.at_unload_safe_point()) return out;
    audio_collect_music(*this);

    // What a destroyed actor owns: every object made by script beneath it.
    // An object of a package stays with its package.
    const auto owner_of = [&](const Object* o) -> Object* {
        for (; o && !o->id; o = o->outer)
            if (o->is_a(actor_class_) && !is_live(o)) return const_cast<Object*>(o);
        return nullptr;
    };
    const bool listed = lk_.lists_dead_actors();
    // World::destroy notes every actor that it ends.
    if (!collect_slow && !destroy_check && ended_.empty()) return out;
    ObjectSet dead;
    size_t actors = 0;
    destroy_reads.created += vm_.created();
    vm_.for_each_created([&](Object& o) {
        if (listed && !(o.lifetime & kMayDie)) return;
        if (auto* actor = owner_of(&o)) {
            dead.insert(&o);
            actors += actor == &o;
        }
    });
    if (destroy_check) {
        ObjectSet noted(ended_.begin(), ended_.end());
        size_t found = 0;
        for (Object* o : dead) if (owner_of(o) == o) {
            ++found;
            if (!noted.count(o)) throw std::logic_error("ME_CHECK_DESTROY: World::destroy did not see the end of " + o->path());
        }
        if (found != noted.size()) throw std::logic_error("ME_CHECK_DESTROY: an actor of the note is no longer there");
    }
    if (dead.empty()) return out;
    // Of each destroyed actor, itself included. Mostly nothing is kept, and
    // then nobody asks.
    std::unordered_map<Object*, std::vector<Object*>> parts;
    const auto find_parts = [&] { for (Object* o : dead) parts[owner_of(o)].push_back(o); };
    if (collect_slow) find_parts();

    // A sound goes on after the end of its actor (0x00b707a0) until here.
    audio_collect_dead(*this, [&](Object* o) { return dead.count(o) != 0; });

    std::unordered_set<Object*> kept;
    std::vector<Object*> work;
    const Object* from = nullptr;
    const std::function<void(Object*)> keep = [&](Object* o) {
        if (!o || !dead.count(o)) return;
        if (holder) holder(from, o);
        // The whole tree stays: its parts find each other by name and Outer.
        Object* actor = owner_of(o);
        if (!kept.insert(actor).second) return;
        if (parts.empty()) find_parts();
        for (auto* part : parts.at(actor)) work.push_back(part);
    };
    ReferenceCleaner own;
    ReferenceCleaner& layouts = unload_slow ? own : lk_.holder_layouts();
    const auto clear = [&](Object* to) {
        Object* actor = owner_of(to);
        if (to != actor) keep(to);
        else if (owner_of(from) != actor) { ++out.cleared; return true; }
        return false;
    };
    const auto scan = [&](Object* o) {
        from = o;
        layouts.clear_if(o->cls, o->props, dead, clear);
        keep(o->archetype);
        keep(o->outer);
        vm_.visit_latent_objects(o, keep);
    };
    if (listed) {
        lk_.for_each_holder([&](Object* o) { if (!dead.count(o)) scan(o); });
        vm_.visit_latent_owners([&](Object* o) {
            from = o;
            if (!dead.count(o)) vm_.visit_latent_objects(o, keep);
        });
    }
    if (!listed || lk_.collector() == Collector::Check) {
        // Behind the list this finds nothing, or a store that was not reported.
        const auto walk = [&](Object* o) {
            const size_t seen = out.cleared + kept.size();
            scan(o);
            if (listed && !(o->lifetime & kHolder) && seen != out.cleared + kept.size()) lk_.report_unlisted(o);
        };
        for (Object* o : lk_.objects()) {
            if (!o) continue;
            walk(o);
            if (o->kind == ObjKind::ScriptStruct) {
                auto* type = static_cast<ScriptStruct*>(o);
                if (!type->defaults.empty()) layouts.clear_if(type, type->defaults.data(), dead, clear);
            }
        }
        vm_.for_each_created([&](Object& o) { if (!dead.count(&o)) walk(&o); });
    }
    from = nullptr;
    for (auto* o : used) keep(o);
    if (kismet_) kismet_->visit_objects(keep);
    audio_visit_objects(*this, keep);
    if (local_player_) local_player_->visit_objects(keep);
    while (!work.empty()) {
        Object* o = work.back();
        work.pop_back();
        scan(o);
    }
    ObjectSet stay, gone;
    for (auto* actor : kept)
        for (auto* part : parts.at(actor)) stay.insert(part);
    const bool all = kept.empty() && !collect_slow;
    if (!all) for (Object* o : dead) if (!stay.count(o)) gone.insert(o);
    const ObjectSet& leave = all ? dead : gone;

    out.kept = kept.size();
    out.actors = actors - kept.size();
    out.objects = leave.size();
    if (destroy_check)
        std::fprintf(stderr, "collected f%d dead_actors=%u objects=%u held=%u\n", frame_,
                     unsigned(out.actors), unsigned(out.objects), unsigned(out.kept));
    ended_.assign(kept.begin(), kept.end());
    if (!leave.empty()) vm_.free_objects(leave);
    return out;
}

}  // namespace amr
