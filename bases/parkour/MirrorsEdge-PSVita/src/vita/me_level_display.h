#pragma once

#include "core/me_campaign.h"
#include "core/streaming.h"
#include "vita/level_resident.h"
#include "vita/me_sp01_vita.h"

namespace amr::vita {

// The game can show only part of an authored set during Kismet exchanges.
// The route predicts reads only. It never grants visibility.
struct LevelDisplay {
    campaign::Levels visible, ahead, keys;
    int zone = -1;
    std::vector<uint8_t> previous;

    levels::Resident::Requests requests;
    bool connected = false;

    bool sample(const campaign::ChapterSpec& chapter, Sp01VitaSession& session, levels::Resident& resident) {
        auto& stream = *session.story().streaming;
        bool changed = sample(chapter, stream.state(), session.target_zone_index());
        if (!stream.sliced()) return changed;
        if (!connected) {
            session.connect_display(resident.share_gate());
            connected = true;
        }
        // A private read or cancellation need not change a single level flag.
        size_t n = 0;
        for (const auto& pair : resident.gate().entries()) {
            if (!stream.owns_display_ticket(pair.first)) continue;
            if (n == requests.size() || requests[n].second != pair.first) {
                const auto& package = pair.second.level;
                const auto* key = chapter.sublevel(package);
                requests.resize(n);
                requests.emplace_back(key ? *key : package, pair.first);
                changed = true;
            }
            ++n;
        }
        if (n != requests.size()) {
            requests.resize(n);
            changed = true;
        }
        return changed;
    }

    bool sample(const campaign::ChapterSpec& chapter, const StreamingState& state, int target) {
        const auto& levels = state.levels();
        bool changed = zone != target || previous.size() != levels.size();
        // The streaming table is append-only. A package spelling from
        // WorldInfo can differ in case from the installed file name.
        for (size_t i = keys.size(); i < levels.size(); ++i) {
            const auto* key = chapter.sublevel(levels[i].name);
            keys.push_back(key ? *key : levels[i].name);
        }
        previous.resize(levels.size());
        for (size_t i = 0; i < levels.size(); ++i) {
            const auto& l = levels[i];
            const uint8_t flags = l.loaded ? (l.visible ? 2 : 1) : 0;
            if (previous[i] != flags) changed = true;
            previous[i] = flags;
        }
        if (!changed) return false;
        zone = target;
        visible.assign(1, chapter.persistent);
        ahead.clear();
        for (size_t i = 0; i < levels.size(); ++i) {
            if (previous[i] == 2) visible.push_back(keys[i]);
            if (previous[i] == 1) ahead.push_back(keys[i]);
        }
        const int next = campaign::zone_to_read(chapter, zone);
        if (next >= 0) {
            const auto& preload = chapter.zones.at(size_t(next));
            ahead.insert(ahead.end(), preload.begin(), preload.end());
        }
        return true;
    }
};

} // namespace amr::vita
