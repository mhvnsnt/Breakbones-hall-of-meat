#pragma once

#include <cstdint>
#include <cstdlib>
#include <map>
#include <string>

namespace amr {

// Trial switch: a level that comes into view starts no read ahead in its own tick, nor in the one after.
// reads_after_show.flag, ME_READS_AFTER_SHOW. A read that the game asked for never waits.
inline bool reads_after_show = std::getenv("ME_READS_AFTER_SHOW") != nullptr;
// Follow the rows of stream-ahead.txt that are marked "trial" too: ahead_trial.flag, ME_AHEAD_TRIAL.
inline bool ahead_trial = std::getenv("ME_AHEAD_TRIAL") != nullptr;
constexpr int kReadsAfterShow = 2;

// One gate per chapter, owned by the game thread. Workers return tickets to
// the owner, never call the gate. Use the canonical package name from the
// streaming level. Repeated demand shares a ticket until cancel or release.
// The display can service entries() even while gameplay waits for a level.
// At a frame boundary, publish only when the game requests visibility and
// both payloads are complete. Published means resident, not always visible:
// hiding a loaded level does not release it. Only its picture may leave when
// another level finds no room, and it is read again before the level shows. Cancel failed/pending loads,
// release published ones on unload. The renderer must still fence GPU use.
class LevelStreamGate {
public:
    using Ticket = uint64_t;
    std::string no_room;  // the level that the display has no memory for while those on screen stay
    // The display can make room when it reads all levels again side by side. That takes as long as a zone: it asks here,
    // and does it once the game stands still behind the loading picture.
    bool reload_wanted = false, reload_now = false;
    struct Entry {
        std::string level;
        bool game_ready = false;
        bool display_ready = false;
        bool published = false;
        bool no_room = false;  // its picture waits for the memory of another
        bool quiet = false;    // the game loads it and does not show it yet
    };

    Ticket request(const std::string& level) {
        if (level.empty()) return 0;
        for (const auto& pair : entries_)
            if (pair.second.level == level) return pair.first;
        entries_.emplace(++last_, Entry{level});
        return last_;
    }

    bool game_ready(Ticket ticket) { return mark(ticket, &Entry::game_ready); }
    bool display_ready(Ticket ticket) { return mark(ticket, &Entry::display_ready); }

    void no_room_for(Ticket ticket, bool waits) {
        if (auto it = entries_.find(ticket); it != entries_.end()) it->second.no_room = waits;
    }

    void quiet_for(Ticket ticket, bool quiet) {
        if (auto it = entries_.find(ticket); it != entries_.end()) it->second.quiet = quiet;
    }

    bool ready(Ticket ticket) const {
        auto it = entries_.find(ticket);
        return it != entries_.end() && it->second.game_ready && it->second.display_ready;
    }

    bool publish(Ticket ticket) {
        auto it = entries_.find(ticket);
        if (it == entries_.end() || it->second.published || !ready(ticket)) return false;
        it->second.published = true;
        return true;
    }

    bool release(Ticket ticket) { return remove(ticket, true); }
    bool cancel(Ticket ticket) { return remove(ticket, false); }

    const std::map<Ticket, Entry>& entries() const { return entries_; }

private:
    bool mark(Ticket ticket, bool Entry::*field) {
        auto it = entries_.find(ticket);
        if (it == entries_.end() || it->second.*field) return false;
        it->second.*field = true;
        return true;
    }

    bool remove(Ticket ticket, bool published) {
        auto it = entries_.find(ticket);
        if (it == entries_.end() || it->second.published != published) return false;
        entries_.erase(it);
        return true;
    }

    Ticket last_ = 0;
    std::map<Ticket, Entry> entries_;
};

} // namespace amr
