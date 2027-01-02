#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <unistd.h>
#ifdef __APPLE__
#include <libproc.h>
#endif

namespace amrtest {

// Bytes that the other threads of this process have read. Their number changes
// as long as a reader moves on, however slow the disk is.
inline uint64_t bytes_read_by_workers() {
#ifdef __APPLE__
    // macOS has no count per thread. The waiting thread reads nothing itself, so
    // the disk reads of the whole process say the same.
    rusage_info_v2 info{};
    if (proc_pid_rusage(getpid(), RUSAGE_INFO_V2, reinterpret_cast<rusage_info_t*>(&info)) != 0) return 0;
    return info.ri_diskio_bytesread;
#else
    uint64_t total = 0;
    std::error_code ec;
    const std::string self = std::to_string(::gettid());
    for (const auto& task : std::filesystem::directory_iterator("/proc/self/task", ec)) {
        if (task.path().filename() == self) continue;
        std::ifstream io(task.path() / "io");
        std::string key;
        uint64_t value = 0;
        if (io >> key >> value && key == "rchar:") total += value;
    }
    return total;
#endif
}

// Waits for a background read. A slow disk is no failure: only a reader that
// reads nothing at all for `stall` is one.
template <class Finished>
bool wait_for_reads(Finished finished, std::chrono::milliseconds stall = std::chrono::seconds(10)) {
    auto seen = bytes_read_by_workers();
    auto moved = std::chrono::steady_clock::now();
    while (!finished()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        const auto now = std::chrono::steady_clock::now();
        if (const auto bytes = bytes_read_by_workers(); bytes != seen) {
            seen = bytes;
            moved = now;
        } else if (now - moved > stall) {
            return finished();
        }
    }
    return true;
}

}  // namespace amrtest
