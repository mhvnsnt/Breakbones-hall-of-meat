#pragma once
// What a run showed around the events of the engine, for tools/device_check.py.
//
// An event opens a window. Each frame that the program presents in a window leaves 16 x 9 pixels of the picture,
// read from the buffer on display. Outside the windows one frame in thirty does. All of it stays in memory
// until the game stands still: nothing is formatted or written while it plays.
//
//   device part=<scene of this run> chapter=<id> from=<checkpoint>
//   device f=<frame> ev=<event or -> id=<object or -> quad=<r,g,b,a or -> grid=<144 values rrggbb or -> nomat=<n> ms=<time>
//          fx=<sprite batches drawn>/<sprite emitters in view> fxmesh=<mesh effects drawn>/<mesh emitters in view>
//
//   voice f=<frame> cue=<name> speaker=<actor> energy=<RMS of its first audible block, after every gain>
//
// `quad` is what the renderer was asked to draw over the picture. Only `grid` says what the screen showed.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "automation/effects_in_view.h"
#include "core/audio_runtime.h"
#include "core/engine_events.h"
#include "core/particle_source.h"
#include "core/player.h"
#include "core/streaming.h"
#include "core/world.h"

namespace amr::vita {

struct ScreenGrid {
    static constexpr int kWide = 16, kHigh = 9, kPoints = kWide * kHigh;
    uint8_t rgb[kPoints * 3];

    // The middle of each cell of a picture whose pixels are R, G, B, A bytes. `pitch` is in pixels.
    void sample(const void* pixels, int pitch, int width, int height) {
        const auto* base = static_cast<const volatile uint32_t*>(pixels);
        uint8_t* out = rgb;
        for (int y = 0; y < kHigh; ++y)
            for (int x = 0; x < kWide; ++x) {
                const uint32_t p = base[(2 * y + 1) * height / (2 * kHigh) * pitch + (2 * x + 1) * width / (2 * kWide)];
                for (int k = 0; k < 3; ++k) *out++ = uint8_t(p >> (8 * k));
            }
    }
};

// A colour drawn over the whole picture. a = 0: none, 1: nothing but the colour.
struct ScreenQuad { float rgba[4]{}; };

class DeviceRecord final : public EngineEvents {
public:
    static constexpr size_t kGrids = 1400, kEvents = 512;
    static constexpr uint32_t kWindow = 45, kApart = 30;  // frames

    // What the render thread hands over with a frame.
    struct Shown {
        DeviceRecord* record = nullptr;  // null: this frame leaves nothing
        uint32_t frame = 0, lacks = 0;
        ScreenQuad quad;
        // One frame in thirty: the effects that the player should see, and what the renderer drew. -1: it cannot tell.
        bool counted = false;
        EffectCount due;
        int sprites = -1, meshes = -1;
    };

    ~DeviceRecord() { listen(false); }
    // Without grids the record keeps the events and the quads: a host has no screen.
    void reserve(bool screen) {
        screen_ = screen;
        rows_.resize(kGrids);
        events_.reserve(kEvents);
        voices_.reserve(kEvents);
        on_ = true;
    }
    bool on() const { return on_; }
    // For the audio options, before the runtime starts. Null when the record is off.
    AudioHeardRing* heard() { return on_ ? &heard_ : nullptr; }
    void listen(bool now) {
        if (now) engine_events = this;
        else if (engine_events == this) engine_events = nullptr;
    }

    // Game thread. A new scene starts its frames again.
    void open_scene(const std::string& chapter, const std::string& checkpoint) {
        if (!on_) return;
        parts_.push_back({chapter, checkpoint});
        checkpoint_ = checkpoint;
        until_ = kWindow;  // the first frames of a scene are an event of their own
        was_alive_ = false;
        pawn_ = nullptr;
        levels_.clear();
        fade_ = 0;
        listen(true);
    }

    // Game thread, after the tick of `frame`. `fade` is the quad that the game wants over the picture. Without a
    // world only the engine speaks.
    void tick(World* w, const StreamingState* streaming, const std::string& checkpoint, uint32_t frame, uint32_t ms,
              const ScreenQuad& fade) {
        if (!on_ || parts_.empty()) return;
        frame_ = frame;
        ms_ = ms;
        for (size_t i = 0; i < waiting_; ++i) {
            auto& e = events_[events_.size() - waiting_ + i];
            e.frame = frame;
            e.ms = ms;
        }
        if (waiting_) until_ = frame + kWindow;
        waiting_ = 0;
        if (w) watch_pawn(*w);
        if (checkpoint != checkpoint_) add("checkpoint", checkpoint_ = checkpoint);
        if (streaming) watch_levels(*streaming);
        if (auto* audio = w ? audio_instance(w->vm()) : nullptr)
            audio->take_heard([&](const std::string& cue, const std::string& speaker, float energy) {
                if (voices_.size() == kEvents) ++lost_events_;
                else voices_.push_back({part(), frame, word(cue), word(speaker), energy});
            });
        const float amount = fade.rgba[3];
        if (amount > 0) {
            if (fade_ <= 0) add("fade_started", "-");
            until_ = std::max(until_, frame + kWindow);
        }
        fade_ = amount;
    }

    // Game thread. What the frame just ticked leaves when it is shown.
    Shown shown(const ScreenQuad& quad, uint32_t lacks = 0) {
        Shown out;
        if (!on_ || parts_.empty()) return out;
        // A long run without a pause keeps the room for its events.
        const auto kept = written_.load(std::memory_order_relaxed) - read_.load(std::memory_order_relaxed);
        if (frame_ > until_ && (frame_ % kApart || kept > kGrids / 2)) return out;
        out.record = this;
        out.frame = frame_ | part() << kPartShift;
        out.quad = quad;
        out.lacks = lacks;
        return out;
    }

    // Game thread, after shown().
    void count_effects(Shown& shown, World& w, const PlayerCameraPOV& view, float aspect) const {
        if (!shown.record || frame_ % kApart) return;
        shown.counted = true;
        shown.due = effects_in_view(w, view, aspect);
    }

    // Display thread, when the picture is on the screen. The host calls it without pixels.
    void present(const Shown& shown, uint32_t ms, const void* pixels, int pitch, int width, int height) {
        const auto n = written_.load(std::memory_order_relaxed);
        if (n - read_.load(std::memory_order_acquire) == rows_.size()) {
            lost_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        auto& row = rows_[n % rows_.size()];
        row.shown = shown;
        row.ms = ms;
        if (pixels) row.grid.sample(pixels, pitch, width, height);
        written_.store(n + 1, std::memory_order_release);
    }

    // The time that present() took, for the report.
    void spent(uint32_t us) {
        if (us > spent_.load(std::memory_order_relaxed)) spent_.store(us, std::memory_order_relaxed);
    }

    // Game thread, while the game stands still. `line` gets one line at a time.
    template<class Line> void write(Line line) {
        if (!on_) return;
        std::string text;
        size_t e = 0;
        const size_t events = events_.size() - waiting_;
        const auto head = [&](uint32_t part) {  // the lines after it belong to this scene
            if (part == printed_) return;
            printed_ = part;
            line("device part=" + std::to_string(part + 1) + " chapter=" + word(parts_[part].chapter) + " from=" + word(parts_[part].checkpoint));
        };
        const auto event_lines = [&](uint64_t before) {
            for (; e < events && (uint64_t(events_[e].part) << kPartShift | events_[e].frame) <= before; ++e) {
                const auto& v = events_[e];
                head(v.part);
                line("device f=" + std::to_string(v.frame) + " ev=" + v.marker + " id=" + v.id + " quad=- grid=- nomat=0 ms=" + std::to_string(v.ms));
            }
        };
        const auto last = written_.load(std::memory_order_acquire);
        for (auto n = read_.load(std::memory_order_relaxed); n != last; ++n) {
            const auto& row = rows_[n % rows_.size()];
            event_lines(row.shown.frame);
            head(row.shown.frame >> kPartShift);
            text = "device f=" + std::to_string(row.shown.frame & kFrameMask) + " ev=- id=- quad=";
            char part[64];
            const auto& q = row.shown.quad.rgba;
            if (q[3] > 0) {
                std::snprintf(part, sizeof part, "%.3f,%.3f,%.3f,%.4f", double(q[0]), double(q[1]), double(q[2]), double(q[3]));
                text += part;
            } else text += '-';
            text += " grid=";
            if (screen_)
                for (uint8_t v : row.grid.rgb) {
                    text += "0123456789abcdef"[v >> 4];
                    text += "0123456789abcdef"[v & 15];
                }
            else text += '-';
            std::snprintf(part, sizeof part, " nomat=%u ms=%u", unsigned(row.shown.lacks), unsigned(row.ms));
            text += part;
            if (row.shown.counted)
                text += effects(" fx=", row.shown.sprites, row.shown.due.sprites) + effects(" fxmesh=", row.shown.meshes, row.shown.due.meshes);
            line(text);
            read_.store(n + 1, std::memory_order_release);
        }
        event_lines(UINT64_MAX);
        for (const auto& v : voices_) {
            head(v.part);
            char energy[32];
            std::snprintf(energy, sizeof energy, "%.1f", double(v.energy));
            line("voice f=" + std::to_string(v.frame) + " cue=" + v.cue + " speaker=" + v.speaker + " energy=" + energy);
        }
        voices_.clear();
        events_.erase(events_.begin(), events_.begin() + std::ptrdiff_t(events));
        line("device lost=" + std::to_string(lost_.exchange(0) + lost_events_) + " longest_read_us=" + std::to_string(spent_.exchange(0)));
        lost_events_ = 0;
    }

    void event(const char* marker, Object* object) override {
        if (!on_) return;
        // The engine speaks inside a tick, before the number of its frame is known here.
        if (add(marker, object ? (object->package ? object->package->name() + "." : "") + names().str(object->name) : "-")) ++waiting_;
    }

private:
    static constexpr uint32_t kPartShift = 24, kFrameMask = (1u << kPartShift) - 1;
    struct Row { Shown shown; uint32_t ms; ScreenGrid grid; };
    struct Event { uint32_t part, frame, ms; const char* marker; std::string id; };
    struct Part { std::string chapter, checkpoint; };
    struct Voice { uint32_t part, frame; std::string cue, speaker; float energy; };

    static std::string effects(const char* name, int drawn, unsigned due) {
        return name + (drawn < 0 ? std::string("-") : std::to_string(drawn)) + "/" + std::to_string(due);
    }
    static std::string word(std::string text) {
        std::replace(text.begin(), text.end(), ' ', '_');
        return text.empty() ? "-" : text;
    }
    uint32_t part() const { return uint32_t(parts_.empty() ? 0 : parts_.size() - 1); }
    bool add(const char* marker, std::string id) {
        if (events_.size() == kEvents) {
            ++lost_events_;
            return false;
        }
        events_.push_back({part(), frame_, ms_, marker, word(std::move(id))});
        until_ = std::max(until_, frame_ + kWindow);
        return true;
    }
    void watch_pawn(World& w) {
        auto* player = w.local_player();
        auto* pawn = player ? w.get_object(player->controller(), "Pawn") : nullptr;
        const bool alive = pawn && w.is_live(pawn) && apt::property(pawn, "Health").as<int>(PropKind::Int) > 0;
        if (was_alive_ && !alive) add("pawn_died", "-");
        // A restart gives the player another pawn, with or without a death before it.
        if (alive && pawn_ && pawn != pawn_) add("restart", "-");
        if (alive) pawn_ = pawn;
        was_alive_ = alive;
    }
    void watch_levels(const StreamingState& state) {
        const auto& levels = state.levels();
        const bool first = levels_.size() != levels.size();
        if (first) levels_.assign(levels.size(), 0);
        for (size_t i = 0; i < levels.size(); ++i) {
            if (!first && levels[i].visible && !levels_[i]) add("level_shown", levels[i].package);
            levels_[i] = levels[i].visible;
        }
    }

    bool on_ = false, screen_ = false, was_alive_ = false;
    uint32_t frame_ = 0, ms_ = 0, until_ = 0, printed_ = UINT32_MAX;
    size_t waiting_ = 0, lost_events_ = 0;
    float fade_ = 0;
    const Object* pawn_ = nullptr;  // only compared
    std::vector<char> levels_;
    std::vector<Event> events_;
    std::vector<Voice> voices_;
    AudioHeardRing heard_;
    std::vector<Part> parts_;
    std::string checkpoint_;
    std::vector<Row> rows_;
    std::atomic<uint32_t> written_{0}, read_{0}, lost_{0}, spent_{0};
};

}  // namespace amr::vita
