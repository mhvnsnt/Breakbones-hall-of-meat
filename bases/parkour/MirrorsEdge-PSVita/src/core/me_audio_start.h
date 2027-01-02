#pragma once

#include <set>
#include <string>

#include "me_campaign.h"

namespace amr::campaign {

// New games share one bank through the first checkpoint transition. Identify
// the music, exterior bed and prop families common to both sides from the
// package layers. Older banks have only labels, so use the same rules there.
class OpeningAudio {
public:
    explicit OpeningAudio(const ChapterSpec& chapter) {
        const auto& levels = chapter.zones.front();
        start_.insert(levels.begin(), levels.end());
        for (const auto& cp : chapter.checkpoints) {
            if (!cp.zone || cp.order <= 0) continue;
            for (const auto& pkg : chapter.zones.at(cp.zone))
                if (!start_.count(pkg)) next_.insert(pkg);
            break;
        }
    }

    void collect(const std::string& pkg, const std::string& path) {
        if (next_.count(pkg) && ends(pkg, "_Aud") && path.find("A_Prop_") == 0)
            props_.insert(path.substr(0, path.find('.')));
    }

    bool bed(const std::string& pkg, const std::string& path) const {
        if (next_.count(pkg)) return ends(pkg, "_Aud") && path.find("A_Prop_") == 0;
        if (!start_.count(pkg)) return false;
        if (path.find(".Music.CS") != path.npos || path.find(".Music.ambience_") != path.npos ||
            path.find("A_Ambience_Wind.") == 0 ||
            (ends(pkg, "_LW") && path.find("A_Ambience_") == 0)) return true;
        const auto family = path.substr(0, path.find('.'));
        return props_.count(family) && path == family + "." + family && start_.count(pkg + "_Aud");
    }

    bool incoming_script(const std::string& pkg) const {
        return next_.count(pkg) && ends(pkg, "_Spt");
    }

    bool initial_script(const std::string& pkg) const {
        return start_.count(pkg) && ends(pkg, "_Spt");
    }

private:
    static bool ends(const std::string& s, const std::string& suffix) {
        return s.size() >= suffix.size() && !s.compare(s.size() - suffix.size(), suffix.size(), suffix);
    }
    std::set<std::string> start_, next_, props_;
};

} // namespace amr::campaign
