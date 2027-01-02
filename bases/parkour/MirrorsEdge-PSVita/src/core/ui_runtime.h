#pragma once

#include <cstdint>
#include <functional>
#include <initializer_list>
#include <map>
#include <string_view>
#include <variant>
#include <vector>

#include "cache_hash.h"

namespace amr {

using UiMovie = uint32_t;
using UiValue = std::variant<std::monostate, bool, int32_t, float, std::string>;
enum class UiEdge : uint8_t { Down, Up };
enum class UiChannel : uint8_t { External, Command };
enum class UiAsset : uint8_t {
    Unknown, Hud, Journal, WeaponFound, Dodge, ShrinkSense, Vents, VorpalBlade,
    FloatCycle, PepperGrinder, Snouts, ClockBombCombat, BlockUmbrella,
    ClockBombBreakableWall, AimingSwitch, Hysteria, ClockBombPressurePad, Weapons, Title, UpgradePrompt,
    HobbyHorse, Gryphon, BoatHud, MusicChallenge, BlockPuzzleTutorial, Count
};

UiAsset ui_asset(std::string_view name);
const char* ui_asset_name(UiAsset asset);

struct UiHud {
    int health = 0, health_max = 0, teeth = 0, weapon = -1;
    bool visible = true, london = false;
    bool hysteria_ready = false, hysteria_active = false;
    int hysteria_count = 0, block_puzzle_steps = 0;
    float hysteria_duration = 0.f;
};

struct UiBoatHud {
    int32_t hp = 0, max_hp = 0, score = 0;
};

struct UiView {
    UiAsset asset;
    int page;
    int outgoing_page;
    float alpha, outgoing_alpha, slide, base_alpha;
    UiHud hud;
    int selection = 0, cost = -1;
    bool continue_enabled = false;
};

class UiRuntime {
public:
    using Receiver = std::function<UiValue(UiMovie, UiChannel, const char*,
                                           std::initializer_list<UiValue>)>;
    using Notice = std::function<void(const char*)>;
    explicit UiRuntime(Receiver receiver = {}, Notice notice = {})
        : receiver_(std::move(receiver)), notice_(std::move(notice)) {}

    // Stable movie instance IDs are supplied by the owning World. A movie can
    // be reopened under the same ID once its previous instance has closed.
    bool open(UiMovie id, UiAsset asset, bool focus, bool capture, std::string_view identity = {});
    bool close(UiMovie id);
    bool focus(UiMovie id, bool focused, bool capture);
    bool pause(UiMovie id, bool paused);
    bool invoke(UiMovie id, std::string_view method, const UiValue& arg = {},
                const UiValue& second = {});
    // A command emitted by an open movie backend, not a synthetic Kismet pin.
    bool movie_command(UiMovie id, const char* command, std::string argument);
    bool set_variable(UiMovie id, std::string_view name, int32_t value);
    const UiBoatHud* boat_hud(UiMovie id) const;
    bool key(UiEdge edge, int code);
    void tick();
    bool gameplay_paused() const;
    UiMovie focused() const;
    bool captures() const;
    int page(UiMovie id) const;
    bool listening(UiMovie id) const;
    std::vector<UiView> views() const;
    uint64_t event_digest() const { return event_count_ ? events_.digest() : 0; }
    uint64_t event_count() const { return event_count_; }
    uint64_t now() const { return tick_; }

private:
    struct Movie {
        UiAsset asset = UiAsset::Unknown;
        uint64_t age = 0, entered = 0, exited = 0, page_changed = 0;
        int page = 0, previous = 0;
        bool closing = false, paused = false;
        bool focused = false, capture = false;
        enum class Upgrade { Inactive, Prompt, Fading, Select, Confirm, Purchased, Exit };
        Upgrade upgrade = Upgrade::Inactive;
        int selection = 0, level = 0, cost = -1, balance = 0;
        bool first_purchased = false;
        uint64_t menu_deadline = 0;
        enum class Title { Hidden, Select, Difficulty, Gamma, Invert, Start, Continue, Dispatched };
        Title title = Title::Hidden;
        uint64_t new_game_due = 0;
        bool continue_enabled = false;
        bool puzzle_started = false;
        bool select_continue = false;
        bool death_dialog = false;
        UiHud hud;
        UiBoatHud boat_pending, boat_published;
    };

    UiValue send(UiMovie id, const char* name, std::initializer_list<UiValue> args = {},
                 UiChannel channel = UiChannel::External);
    void record(UiMovie id, const char* event, std::initializer_list<UiValue> args = {});
    UiValue query(UiMovie id, const char* name, std::initializer_list<UiValue> args = {});
    int query_int(UiMovie id, const char* name);
    bool upgrade_key(UiMovie id, Movie& movie, UiEdge edge, int code);
    bool title_key(UiMovie id, Movie& movie, UiEdge edge, int code);
    void refresh_upgrade(UiMovie id, Movie& movie);
    void finish_weapon_tutorial(UiMovie id);
    void refresh_health(UiMovie id);
    void advance(UiMovie id);

    Receiver receiver_;
    Notice notice_;
    std::map<UiMovie, Movie> movies_;
    std::vector<UiMovie> layers_;
    std::vector<UiMovie> focus_;
    std::vector<UiMovie> tick_ids_;
    CacheHash events_;
    uint64_t tick_ = 0, event_count_ = 0;
};

} // namespace amr
