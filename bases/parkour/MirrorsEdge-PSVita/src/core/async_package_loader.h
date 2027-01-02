#pragma once
#include "package.h"

namespace amr {
struct PrivateCollision;
class CollisionMeshList;
// One private package arena in flight. This worker has no World/VM/Linker or
// game NameTable handle. The owner relocates local names after acquiring it.
class AsyncPackageLoader {
public:
    static constexpr size_t kBudget = 32u * 1024u * 1024u;
    struct CollisionFiles {
        std::string main, volumes;
        std::shared_ptr<CollisionMeshList> meshes, volume_meshes;  // of the worlds that will take them
    };
    // One finished piece of work of the reader, on the engine clock.
    struct ReadMark {
        std::string level;
        bool meshes = false;
        uint64_t begin_us = 0, open_us = 0, tags_us = 0, end_us = 0;  // the clock, two lengths, the clock
        uint64_t run_us = 0;
        unsigned preempted = 0, moved = 0;
        int core = -1, priority = 0;
    };
    struct Result {
        std::unique_ptr<Package> package;
        std::shared_ptr<PrivateCollision> collision;
        Package::StageMisses skipped;
        uint64_t collision_us = 0, native_us = 0, native_bytes = 0, staged_bytes = 0;
        std::string error;
        uint64_t request_us=0, start_us=0, finish_us=0, take_us=0, idle_us=0, overlap_us=0, busy_declines=0;
        uint64_t open_us = 0, tags_us = 0, wait_us = 0, relocate_us = 0;
        uint64_t read_us=0, parse_us=0;
        uint64_t bytes = 0, reads = 0, resident = 0;
    };
    AsyncPackageLoader(std::string directory, std::string pack_id);
    ~AsyncPackageLoader();
    bool prefetch(const std::string& level, bool demand = false);
    Result take(const std::string& level);
    // The path comes from the owner's staged manifest. Read and decompress
    // bodies, including fields, without interpreting a class on this thread.
    bool start_bodies(const std::string& level, const std::string& path,
                      const CollisionFiles& collision = {});
    bool poll_bodies(const std::string& level, unsigned& units, Result& result, bool speculative = false);
    // Follow-up reads after private instancing has resolved component references.
    bool start_meshes(const Package& package, const std::vector<size_t>& indices, size_t budget);
    bool poll_meshes(Package& package, bool speculative);
    void release_cancelled();
    void cancel(const std::string& level);
    // Every read that ended since the last call, a cancelled one too.
    std::vector<ReadMark> take_marks();
    // True while a request holds the reader. A host can wait for a cancelled one.
    bool busy(bool wait = false);
    // A cancelled read still owns its buffers. Only an unpaced host run
    // can afford to wait for them before starting the required mesh batch.
    bool meshes_busy(bool ahead, bool realtime) { return busy(!ahead && !realtime); }
private:
    bool start(const std::string& level, const std::string& path, const CollisionFiles& collision = {});
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace amr
