#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <sys/stat.h>
#ifdef __vita__
#include <psp2/io/stat.h>
#endif

namespace amr {

// The size, times and place of a regular file. Two equal versions of one path
// name the same bytes, so a reader can skip reading them again.
using FileVersion = std::array<uint64_t, 7>;

#ifdef __vita__
using FileStat = SceIoStat;
#else
using FileStat = struct stat;
#endif

// False for a missing or special file.
bool version_of(const FileStat& info, FileVersion& version);
bool file_version(const std::string& path, FileVersion& version);

}  // namespace amr
