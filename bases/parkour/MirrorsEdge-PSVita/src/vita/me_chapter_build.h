#pragma once

#include <cstdio>
#include <string>

#include "core/level_collision.h"
#include "core/vfs.h"
#include "core/me_campaign.h"
#include "vita/level_pack.h"

namespace amr {
// Whether the files of a chapter in `folder` are whole and were cooked by the cores of this program
// (docs/engine/platform-chapter-of-another-build.md). Empty when they are, else the first thing that is wrong. A chapter is a package
// of its own, so the card can hold one of another build, or half of one.
inline std::string chapter_build_problem(const campaign::ChapterSpec& chapter, const std::string& folder) {
    const auto is_file = [](const std::string& path) {
        return vfs::exists(path);
    };
    // The installer takes the receipt away first and writes it last. A card that it never wrote has neither file.
    if (is_file(folder + ".manifest") && !is_file(folder + ".receipt")) return "its install was cut";
    for (size_t i = 0; i < chapter.provider_count(); ++i) {
        const std::string dir = folder + "/" + chapter.provider_dir(i), index = dir + "/alc3.sources";
        // As in the level pack: a zone that only a restore needs can be absent as a whole.
        if (i && i < chapter.zones.size() && !is_file(index) && !is_file(dir + "/zone.levels")) continue;
        if (!is_file(index)) return "no " + index;
        std::string revision;
        if (!LevelCollisionSourceHashes().open_samples(index, &revision))
            return "stale or cut " + index + (revision.empty() ? "" : ", cooked by " + revision);
    }
    std::string why;
    if (!vita::levels::use_level_pack(folder + "/levels.vlp", folder, chapter.persistent, chapter.zones.size(), why)) return why;
    return {};
}
}  // namespace amr
