#pragma once

#include "core/vfs.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/me_campaign.h"
#include "core/me_save.h"
#include "core/names.h"

namespace amr {
// Reads the level sets of one described chapter from its table on the card, with the parser of the host tools
// (docs/engine/format-live-level-sets.md). Returns false when there is no file, and then nothing changes. Throws when the
// file cannot be used: a chapter with such a file is not complete without it.
inline bool read_chapter_table(const std::string& path, const std::string& id) {
    if (!vfs::exists(path)) return false;
    auto table = amr::vfs::input(path, std::ios::binary);
    if (!table) throw std::runtime_error("cannot open it");
    const auto has_sets = [&] {
        const auto* spec = campaign::chapter_for_id(id);
        return spec && !(spec->live_sets.empty() && spec->loads.empty() && spec->streaming_volumes.empty());
    };
    if (has_sets()) throw std::runtime_error("the level sets are already known");
    campaign::add_chapters(table);
    // The parser passes over a table that does not list the levels of the chapter as the program does.
    if (!has_sets()) throw std::runtime_error("no level set for the levels of " + id);
    return true;
}

// The story chapters with files under `root`, in story order. The prologue has its own folder names. The program itself
// describes only the first ones; a later chapter counts when it brings the table that describes it, or a pack that can hold one
// (docs/engine/platform-later-chapters-start.md).
inline std::vector<MeChapter> chapters_on_card(const std::string& root) {
    std::vector<MeChapter> out;
    for (size_t i = 1; i < std::size(kMeChapterIds); ++i) {
        const auto chapter = MeChapter(i);
        const std::string id = me_chapter_id(chapter), folder = root + "/" + NameTable::lower(id);
        const auto* spec = campaign::chapter_for_id(id);
        const bool loose = spec ? vfs::exists((chapter == MeChapter::SP01 ? root + "/sp01_z0" : folder + "/E0") + "/scene/" +
                                              spec->persistent + ".vsc")
                                : vfs::exists(folder + "/chapter.tsv");
        if (loose || (!vfs::exists(root + "/loose_files.flag") && vfs::exists(folder + ".mepak"))) out.push_back(chapter);
    }
    return out;
}

// The description of a chapter of chapters_on_card, with its level sets when it brings a table; `table` tells whether it did.
// Throws when nothing describes the chapter. Its pack must be mounted.
inline const campaign::ChapterSpec& describe_chapter(const std::string& folder, const std::string& id, bool& table) {
    table = read_chapter_table(folder + "/chapter.tsv", id);
    const auto* spec = campaign::chapter_for_id(id);
    if (!spec) throw std::runtime_error("no chapter.tsv describes " + id);
    return *spec;
}
}  // namespace amr
