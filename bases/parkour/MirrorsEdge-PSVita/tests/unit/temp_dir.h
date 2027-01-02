#pragma once

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>
#include <unistd.h>

namespace amrtest {

struct TempDir {
    explicit TempDir(const char* pattern)
        : path((std::filesystem::temp_directory_path() / pattern).string()) {
        if (!mkdtemp(path.data()))
            throw std::system_error(errno, std::generic_category(), path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    std::string path;
};

}  // namespace amrtest
