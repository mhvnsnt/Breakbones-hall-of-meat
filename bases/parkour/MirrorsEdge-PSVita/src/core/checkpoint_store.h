#pragma once

#include <array>
#include <cstddef>
#include <functional>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "vm.h"

namespace amr {

bool checkpoint_supported_map(const std::string& map);

using CheckpointBytes = std::vector<uint8_t>;

struct CheckpointWriter {
    CheckpointBytes bytes;
    void byte(uint8_t v);
    void word(uint32_t v);
    void patch(size_t offset, uint32_t v);
    void real(float v);
    void text(const std::string& v);
    void blob(const CheckpointBytes& v);
};

struct CheckpointReader {
    const CheckpointBytes& bytes;
    size_t pos = 0;
    uint8_t byte();
    uint32_t word();
    float real();
    std::string text();
    CheckpointBytes blob();
    uint32_t count(uint32_t limit);
    void end() const;
};

struct CheckpointLevelState {
    std::string name;
    bool load = false, visible = false;
};
struct CheckpointActorRecord {
    std::string path, type;
    CheckpointBytes data;
};
struct CheckpointSnapshot {
    std::string core_revision, pack_id;
    std::string map;
    uint8_t difficulty = 1;
    uint32_t date[4] = {};
    Vec3 location{};
    std::vector<CheckpointLevelState> levels;
    std::vector<CheckpointActorRecord> actors;
    CheckpointBytes manager, game, controller;
    std::array<uint32_t, 70> chapter_locks{};
    CheckpointBytes kismet;
    std::string cue;
};

constexpr size_t kCheckpointOffset = 0x19000;
constexpr size_t kCheckpointMaxBytes = 4 * 1024 * 1024;
constexpr const char* kCheckpointFilename = "Alice2Checkpoint.sav";

CheckpointBytes encode_checkpoint(const CheckpointSnapshot& record);
bool decode_checkpoint(const CheckpointBytes& bytes, CheckpointSnapshot& record, std::string& error);
bool read_checkpoint(const std::string& dir, CheckpointSnapshot& record, std::string& error);
// The worker and fault-injection tests share the same write and commit paths.
// Callbacks return a negative error code on failure. A successful write returns
// the byte count, exists/valid return 1 for yes or 0 for no, other calls return 0.
struct CheckpointWriteOps {
    std::function<int(const uint8_t*, size_t)> write;
    std::function<int()> sync, close;
};
bool checkpoint_write_temp(const CheckpointBytes& bytes, const CheckpointWriteOps& ops,
                           std::string& error);
// Commit a synced temporary using a filesystem without overwrite-rename.
struct CheckpointRenameOps {
    std::function<int(const std::string&)> exists, valid, remove;
    std::function<int(const std::string&, const std::string&)> rename;
    std::function<int()> sync;
};
bool checkpoint_rotate(const std::string& path, const std::string& temp,
                       const CheckpointRenameOps& ops, std::string& error);
bool checkpoint_can_finish(unsigned pending, float activation, float now, size_t latent);

// Owns one worker, which only receives value data. During a write the newest
// pending snapshot replaces any snapshot not yet picked up by the worker.
class CheckpointStore {
public:
    using Log = std::function<void(const std::string&)>;
    explicit CheckpointStore(std::string dir);
    ~CheckpointStore();
    void submit(CheckpointSnapshot record);
    // Emit the latest success and failure since the last poll, with counts.
    // True once this worker has successfully published a slot.
    bool report(const Log& log);
    void drain(const Log& log);
private:
    struct Worker;
    std::unique_ptr<Worker> worker_;
};

} // namespace amr
