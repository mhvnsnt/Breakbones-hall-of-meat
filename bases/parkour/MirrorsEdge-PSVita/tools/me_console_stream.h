#pragma once
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>

#include "core/me_sp01.h"
#include "core/streaming.h"
#include "vita/present_timing.h"

namespace amr {

// Streams as slowly as the console did, on any host and the same each time.
// ME_STREAM_CONSOLE names a file of tools/console_stream_model.py. The figures
// follow the checkpoints, not the frame number: a door that opens sooner moves
// the rest of the route.
class ConsoleStream {
    std::shared_ptr<StreamModel> model_;
    std::map<std::string, int> marks_;
    std::map<std::string, unsigned, AsciiCaseInsensitiveLess> display_;
    struct Left { unsigned us; float late; };
    std::map<int, Left> free_;
    std::string checkpoint_;
    int since_ = 0;
    static constexpr int kGroup = 25;            // STEP of the figures
    static constexpr float kUncounted = 3000.f;  // microseconds
    // ME_STREAM_SPENT names a file: tick, room of the tick, time of the streaming, 1 for a tick that was slow anyway.
    std::FILE* spent_ = std::getenv("ME_STREAM_SPENT") ? std::fopen(std::getenv("ME_STREAM_SPENT"), "w") : nullptr;
    float room_ = 0;
    double before_ = 0;
    bool slow_ = false;
    const bool flat_ = std::getenv("ME_STREAM_WAIT_FLAT") != nullptr;
    // The rule of the game. With ME_STREAM_ELASTIC, the room of the running tick.
    const bool fixed_ = std::getenv("ME_STREAM_ELASTIC") == nullptr;

public:
    explicit ConsoleStream(const char* path) {
        if (!path || !*path) return;
        std::ifstream file(path);
        model_ = std::make_shared<StreamModel>();
        for (std::string line; std::getline(file, line);) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream row(line);
            std::string kind, name;
            row >> kind >> name;
            if (kind == "record") row >> model_->record_us[name];
            else if (kind == "reader") {
                auto& r = model_->reader[name];
                if (row >> r.bodies >> r.meshes && !(row >> r.shared)) {  // an older file has no share
                    r.shared = 1;
                    row.clear();
                }
            } else if (kind == "display") row >> display_[name];
            else if (kind == "mark") row >> marks_[name];
            else if (kind == "free") row >> free_[std::stoi(name)].us >> free_[std::stoi(name)].late;
            else row.setstate(std::ios::failbit);
            if (!row) throw std::runtime_error("console stream figures: " + line);
        }
        if (model_->record_us.empty() || model_->reader.empty() || marks_.empty() || free_.empty())
            throw std::runtime_error(std::string("console stream figures: incomplete ") + path);
    }
    explicit operator bool() const { return bool(model_); }
    // The time that the display needs for its half of a level, when the file has it.
    std::function<unsigned(const std::string&)> display() const {
        if (display_.empty()) return {};
        return [this](const std::string& level) {
            const auto it = display_.find(level);
            return it == display_.end() ? 0u : it->second;
        };
    }

    // Before each game tick, as the console's frame does.
    void frame(sp01::Session& story, int frame, bool display_reads = false) {
        if (!model_) return;
        model_->display_reads = display_reads;
        auto& stream = *story.streaming;
        stream.simulate(model_);
        if (story.active_checkpoint() != checkpoint_) {
            checkpoint_ = story.active_checkpoint();
            since_ = frame;
        }
        Left left{18000, 0.f};
        int place = frame;
        const auto mark = marks_.find(checkpoint_);
        if (!story.awaits_levels() && mark != marks_.end()) {
            int tick = mark->second + frame - since_;
            for (const auto& other : marks_)  // stay before the next checkpoint
                if (other.second > mark->second) tick = std::min(tick, other.second - 1);
            const auto after = free_.upper_bound(tick);
            left = (after == free_.begin() ? after : std::prev(after))->second;
            place = tick;
        }
        // The frame's own rule, fed with the time that the console had left.
        vita::ArrivalBudget budget;
        budget.sample(30333 - std::min(30333u, left.us), 0);
        // The table holds means, floors included. Give the share of the slow
        // ticks no room at all, and the others what is left of the mean after
        // the snapshot, which the table does not count.
        const int slow = int(std::ceil(left.late * float(kGroup)));
        float room = float(left.us);
        if (slow < kGroup) room = (room - 1000.f * left.late) / (1.f - left.late) - kUncounted;
        const bool full = left.us >= 18000;
        const bool none = !full && place % kGroup < slow;
        room = full ? 18000.f : none ? 0.f : std::max(0.f, room);
        if (spent_) {
            if (frame) std::fprintf(spent_, "%d %.0f %.0f %d\n", frame - 1, room_, model_->now_us - before_, int(slow_));
            room_ = room;
            before_ = model_->now_us;
            slow_ = none;
        }
        if (!fixed_) {
            stream.set_tick_end(uint64_t(model_->now_us + room), budget.target_us);
            return;
        }
        stream.set_slice_time(budget.target_us);
        stream.set_wait_rise(flat_ ? 0 : Streaming::kWaitMostUs);
    }
};

}  // namespace amr
