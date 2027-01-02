#pragma once

#include "core/me_save.h"
#include "core/vfs.h"
#include <stdexcept>

namespace amr::vita {
// A story chapter stores chapter-relative names. The prologue spans two
// siblings (sp01_z0 and sp01_z2), so its names start at the data root.
class ChapterMount {
    std::string path_;
public:
    ChapterMount(const std::string& root, MeChapter chapter) {
        const auto folder = root + "/" + vfs::normalize(me_chapter_id(chapter));
        const auto pack = folder + ".mepak";
        if (vfs::exists(root + "/loose_files.flag") || !vfs::exists(pack)) return;
        path_ = pack;
        std::string why;
        if (!vfs::mount_pack(path_, chapter == MeChapter::SP01 ? root : folder, &why))
            throw std::runtime_error(why);
    }
    ChapterMount(const ChapterMount&) = delete;
    ChapterMount& operator=(const ChapterMount&) = delete;
    ~ChapterMount() { if (!path_.empty()) vfs::unmount_pack(path_); }
};
} // namespace amr::vita
