// The order of the particle tick: every actor that owns a component, as the actor list has them,
// each with the numbers of its records from the oldest to the newest.
//
// Shots make and destroy actors in most ticks of a fight. The order follows these single changes.
// It is built from the whole actor list only when that list changed without a report.
#pragma once

#include <algorithm>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace amr {

struct Object;

class ParticleOrder {
public:
    struct Group {
        Object* actor;
        const std::vector<uint32_t>* serials;
        bool eligible = false;
    };
    std::vector<Group>& groups() { return groups_; }
    uint32_t builds() const { return builds_; }  // times the whole list was read

    // The owner of this record is another one, or the record is gone.
    void owner_changed(uint32_t serial) {
        if (changed_.size() < kMost) changed_.push_back(serial);
        else whole_ = true;
    }
    // The actor came to the end of the list or left it. `revision` is that of the list with it.
    // Null when actors left whose records are all reported as changed: only the revision is new.
    void actor_moved(Object* actor, uint64_t revision) {
        if (heard_ + 1 != revision || moved_.size() == kMost) return;
        heard_ = revision;
        moved_.push_back(actor);
    }
    // Brings the groups up to date. owner_of(serial) is the owner of a record now, null for none.
    // With `rebuild` a change is not followed: the whole order is built, as it was before.
    template <class OwnerOf>
    void refresh(const std::vector<Object*>& actors, uint64_t revision, uint32_t records, OwnerOf&& owner_of,
                 bool rebuild = false) {
        if (!whole_ && changed_.empty() && moved_.empty() && heard_ == revision) return;
        if (whole_ || rebuild || heard_ != revision) build(actors, records, owner_of, rebuild);
        else follow(actors, records, owner_of);
        changed_.clear();
        moved_.clear();
        heard_ = revision;
        whole_ = false;
    }

private:
    static constexpr size_t kMost = 256;

    template <class OwnerOf>
    void build(const std::vector<Object*>& actors, uint32_t records, OwnerOf& owner_of, bool former) {
        ++builds_;
        // The former program kept the owners when only the actor list had changed.
        if (!former || whole_ || !changed_.empty()) {
            by_owner_.clear();
            filed_.assign(records, nullptr);
            for (uint32_t i = 0; i < records; ++i)
                if ((filed_[i] = owner_of(i))) by_owner_[filed_[i]].push_back(i);
        }
        groups_.clear();
        if (by_owner_.empty()) return;
        for (Object* actor : actors) {
            const auto it = by_owner_.find(actor);
            if (it != by_owner_.end()) groups_.push_back({actor, &it->second});
        }
    }

    template <class OwnerOf>
    void follow(const std::vector<Object*>& actors, uint32_t records, OwnerOf& owner_of) {
        // An actor without a record has no group and needs none.
        wanted_.clear();
        bool level_left = false;
        for (Object* actor : moved_) {
            level_left |= !actor;
            if (!by_owner_.count(actor)) continue;
            drop(actor);
            want(actor);
        }
        filed_.resize(records, nullptr);
        for (uint32_t serial : changed_) {
            Object *&filed = filed_[serial], *now = owner_of(serial);
            if (filed != now) refile(serial, filed, now);
            // The owner may be one of the actors that left: ask the list.
            if (level_left && now) {
                drop(now);
                want(now);
            }
        }
        wanted_.erase(std::remove_if(wanted_.begin(), wanted_.end(),
            [&](Object* actor) { return !by_owner_.count(actor); }), wanted_.end());
        // New owners are mostly new actors, near the end of the list.
        size_t before = groups_.size();
        for (size_t i = actors.size(); i-- > 0 && !wanted_.empty();) {
            if (before && groups_[before - 1].actor == actors[i]) { --before; continue; }
            const auto it = std::find(wanted_.begin(), wanted_.end(), actors[i]);
            if (it == wanted_.end()) continue;
            groups_.insert(groups_.begin() + std::ptrdiff_t(before), Group{actors[i], &by_owner_.find(actors[i])->second});
            *it = wanted_.back();
            wanted_.pop_back();
        }
    }
    void refile(uint32_t serial, Object*& filed, Object* now) {
        if (filed) {
            const auto it = by_owner_.find(filed);
            auto& list = it->second;
            list.erase(std::lower_bound(list.begin(), list.end(), serial));
            if (list.empty()) {
                drop(filed);
                by_owner_.erase(it);
            }
        }
        if (now) {
            auto& list = by_owner_[now];
            if (list.empty()) want(now);
            list.insert(std::lower_bound(list.begin(), list.end(), serial), serial);
        }
        filed = now;
    }
    void drop(const Object* actor) {
        const auto it = std::find_if(groups_.begin(), groups_.end(), [&](const Group& g) { return g.actor == actor; });
        if (it != groups_.end()) groups_.erase(it);
    }
    void want(Object* actor) {
        if (std::find(wanted_.begin(), wanted_.end(), actor) == wanted_.end()) wanted_.push_back(actor);
    }

    std::unordered_map<const Object*, std::vector<uint32_t>> by_owner_;
    std::vector<Group> groups_;
    std::vector<Object*> filed_;     // the owner each record is listed under
    std::vector<uint32_t> changed_;  // records and actors to look at again
    std::vector<Object*> moved_, wanted_;
    uint64_t heard_ = 0;  // the revision of the actor list that groups_ and moved_ give together
    uint32_t builds_ = 0;
    bool whole_ = true;
};

}  // namespace amr
