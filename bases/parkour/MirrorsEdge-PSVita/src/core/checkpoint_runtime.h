#pragma once

#include <functional>
#include <memory>

#include "checkpoint_store.h"

namespace amr {
class Streaming;
class World;
struct GameStartup;
void register_checkpoint_natives(Vm& vm);
// UTC year, month, day and second of day, as std::gmtime gives them.
void checkpoint_utc_date(int64_t seconds, uint32_t date[4]);

// One local-profile checkpoint lane. All UObjects stay on the world owner.
// The worker receives only immutable snapshot values.
class CheckpointRuntime {
public:
    CheckpointRuntime(std::string dir, Streaming* stream, CheckpointStore::Log log,
                      std::string pack_id, std::function<int64_t()> utc_seconds = {});
    bool request(World& world, Object* controller);
    void poll_write(World& world);
    void end_tick(World& world);
    void drain();

private:
    CheckpointStore store_;
    Streaming* stream_;
    CheckpointStore::Log log_;
    std::string pack_id_;
    std::function<int64_t()> utc_seconds_;
    uint8_t pending_ = 0;
    Vec3 location_{};
};

struct CheckpointBootOrder {
    std::vector<std::string> startup, loaded;
};
void checkpoint_validate_runtime(Vm& vm, const CheckpointSnapshot& record);
CheckpointBootOrder checkpoint_boot_order(const CheckpointSnapshot& record);

// Story travel carries the profile but never a checkpoint's world, placement,
// timers or actor identities to the new map.
struct ChapterProgress {
    CheckpointBytes game, controller;
};
ChapterProgress capture_chapter_progress(World& world, const GameStartup& game);
void apply_chapter_progress(World& world, const GameStartup& game, const ChapterProgress& progress);

void checkpoint_apply_game(World& world, Object* game, const CheckpointSnapshot& record);
// Returns the last completed world frame, used by a tape to resume its input schedule.
int checkpoint_apply(World& world, Streaming* streaming, const GameStartup& game,
                     const CheckpointSnapshot& record, const CheckpointStore::Log& log);

} // namespace amr
