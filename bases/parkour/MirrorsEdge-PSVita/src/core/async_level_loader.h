#pragma once
#include "cache_hash.h"
#include "collision.h"
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>
namespace amr {
// Read the entire source, including the final EOF check. The caller retains
// the descriptor and checks its file version before and after this operation.
struct CollisionSourceRead {
    uint64_t bytes = 0, io_us = 0, sha_us = 0, overlap_us = 0;
    bool pipelined = false;
    Sha256Digest digest{};
    bool run(const std::function<int64_t(uint8_t*,size_t)>& read, uint64_t expected, bool allow_pipeline);
};

// Depth-one immutable payload worker. All methods except the private worker
// run on the game owner. It never sees World/VM/Linker/NameTable pointers.
class AsyncLevelLoader {
public:
    static constexpr size_t kBudget = 32u * 1024u * 1024u;
    struct Result {
        std::unique_ptr<CollisionGeometry> geometry;
        std::vector<std::string> sources;
        std::vector<uint8_t> key;
        std::string error;
        uint64_t request_us=0, start_us=0, finish_us=0, take_us=0, idle_us=0, overlap_us=0, busy_declines=0;
        uint64_t prepare_us = 0, wait_us = 0;
        uint64_t stored_corners = 0, computed_corners = 0, corners_us = 0;
        bool contains_corners = false;
        CollisionGeometry::LevelPrepareCost cost;
    };
    AsyncLevelLoader(const std::string& directory, const std::string& package_dir,
                     const std::string& coalesced, const std::string& pack_id, unsigned format = 1,
                     bool verify_corners = false);
    ~AsyncLevelLoader();
    bool prefetch(const std::string& level, bool demand = false);
    Result take(const std::string& level);
    void cancel(const std::string& level);
    bool contains(const std::string& level) const { return entries_.count(level)!=0; }
    const std::string& error() const { return error_; }
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::map<std::string, std::pair<std::string, size_t>> entries_;
    std::string error_;
};
}
