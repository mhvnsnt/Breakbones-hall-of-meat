// A stage that lacks the collision of a zone still plays when another zone has the same file, but the level then loads on
// the game thread and arrives at another tick than on the console. A whole zone can be absent without a word in the log.
#pragma once
#include <algorithm>
#include "core/vfs.h"
#include <string>
#include <vector>

#include "automation/route.h"
#include "core/level_collision.h"
#include "core/me_campaign.h"

namespace amr {
// The first thing that a zone of the chapter lacks, or an empty text.
inline std::string stage_gap(const campaign::ChapterSpec& chapter, const std::string& stage) {
    const auto is_file = [](const std::string& path) {
        return vfs::exists(path);
    };
    const bool prologue = chapter.id == "SP01a";  // one directory for all zones, two for their collision
    for (size_t i = 0; i < chapter.zones.size(); ++i) {
        const std::string zone = prologue ? stage : stage + "/E" + std::to_string(i);
        for (const auto& level : chapter.zones[i]) {
            const std::string file = "/" + level + ".alc";
            if (prologue ? !is_file(zone + "/zone0" + file) && !is_file(zone + "/zone2" + file)
                         : !is_file(zone + "/collision" + file))
                return "no collision of " + level + " in " + zone;
        }
        const auto index = zone + "/alc3.sources";
        if (!is_file(index)) return "no " + index;
        // The cook of the prologue does not renew its index. A stale one makes the start slower there, no more.
        std::string revision;
        if (!prologue && !LevelCollisionSourceHashes().open_samples(index, &revision))
            return "stale " + index + (revision.empty() ? "" : ", cooked by " + revision);
    }
    return {};
}

// The zones that a run entered against those of the checkpoints on its route: each of these in this order, and no other.
// Empty when they agree. A checkpoint can come before the exchange of the levels, so a run that ends inside the chapter
// may lack its last zone. A zone inside another that was entered may be missing. The prologue has checkpoints in zones that it never draws alone, so it is not judged.
inline std::string zone_gap(const campaign::ChapterSpec& chapter, const std::vector<::route::Step>& steps,
                            const std::string& start, const std::vector<int>& entered) {
    if (chapter.id == "SP01a") return {};
    std::vector<int> asked;
    bool begun = false, whole = false;
    for (const auto& step : steps) {
        begun |= step.op == "check" && step.name == start;
        const auto* at = begun && step.op == "check" ? chapter.checkpoint(step.name) : nullptr;
        if (!at) continue;
        if (asked.empty() || asked.back() != int(at->zone)) asked.push_back(int(at->zone));
        whole = std::none_of(chapter.checkpoints.begin(), chapter.checkpoints.end(),
                             [&](const auto& other) { return other.order > at->order; });
    }
    // All of a zone can be part of the one before it, which is then still drawn: nothing is left out.
    const auto levels = [&](int zone) {
        return size_t(zone) < chapter.zones.size() ? chapter.zones[size_t(zone)] : campaign::Levels{};
    };
    asked.erase(std::remove_if(asked.begin(), asked.end(), [&](int zone) {
        const auto part = levels(zone);
        return !part.empty() && std::find(entered.begin(), entered.end(), zone) == entered.end() &&
               std::any_of(entered.begin(), entered.end(), [&](int other) {
                   const auto all = levels(other);
                   return std::all_of(part.begin(), part.end(), [&](const auto& level) {
                       return std::find(all.begin(), all.end(), level) != all.end(); });
               });
    }), asked.end());
    size_t found = 0;
    bool other = false;
    for (const int zone : entered) {
        if (found < asked.size() && asked[found] == zone) ++found;
        other |= std::find(asked.begin(), asked.end(), zone) == asked.end();
    }
    if (!other && (found == asked.size() || (!whole && found > 0 && found + 1 == asked.size()))) return {};
    const auto text = [](const std::vector<int>& zones) {
        std::string out;
        for (const int zone : zones) out += ' ' + std::to_string(zone);
        return out;
    };
    return "entered the zones" + text(entered) + ", the checkpoints lie in" + text(asked);
}
}  // namespace amr
