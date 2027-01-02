#include "core/vfs.h"
#include "file_version.h"

namespace amr {

#ifdef __vita__
bool version_of(const FileStat& s, FileVersion& v) {
    if ((!SCE_S_ISREG(s.st_mode) && !SCE_SO_ISREG(s.st_attr)) || s.st_size < 0) return false;
    auto date = [](const SceDateTime& t) {
        return (((((uint64_t(t.year)*13+t.month)*32+t.day)*24+t.hour)*60+t.minute)*60+t.second)*1000000+t.microsecond;
    };
    v={uint64_t(s.st_size),s.st_mode,s.st_attr,date(s.st_ctime),date(s.st_mtime),0,0};
    return true;
}
bool file_version(const std::string& path, FileVersion& v) {
    FileStat s{};
    return (sceIoGetstat(path.c_str(), &s) >= 0 && version_of(s, v)) || vfs::packed_version(path,v);
}
#else
bool version_of(const FileStat& s, FileVersion& v) {
    if (!S_ISREG(s.st_mode) || s.st_size < 0) return false;
#ifdef __APPLE__
    const auto c=s.st_ctimespec, m=s.st_mtimespec;
#else
    const auto c=s.st_ctim, m=s.st_mtim;
#endif
    v={uint64_t(s.st_size),uint64_t(s.st_dev),uint64_t(s.st_ino),
       uint64_t(c.tv_sec),uint64_t(c.tv_nsec),uint64_t(m.tv_sec),uint64_t(m.tv_nsec)};
    return true;
}
bool file_version(const std::string& path, FileVersion& v) {
    FileStat s{};
    return (!stat(path.c_str(), &s) && version_of(s, v)) || vfs::packed_version(path,v);
}
#endif

}  // namespace amr
