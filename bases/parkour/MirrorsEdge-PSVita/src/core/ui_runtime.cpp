#include "ui_runtime.h"

#include "perf.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace amr {
namespace {

struct AssetInfo { const char* name; int pages; UiEdge edge; };
constexpr AssetInfo assets[] = {
    {"", 0, UiEdge::Up}, {"HUD", 0, UiEdge::Up}, {"inGameMenu", 0, UiEdge::Up},
    {"weaponFound", 0, UiEdge::Up}, {"Dodge", 1, UiEdge::Up}, {"ShrinkSense", 2, UiEdge::Down},
    {"Vents", 3, UiEdge::Up}, {"VorpalBlade", 1, UiEdge::Up}, {"FloatCycle", 2, UiEdge::Up},
    {"PepperGrinder", 1, UiEdge::Up}, {"Snouts", 4, UiEdge::Up},
    {"ClockBombCombat", 2, UiEdge::Up}, {"BlockUmbrella", 2, UiEdge::Up},
    {"ClockBombBreakableWall", 3, UiEdge::Up}, {"AimingSwitch", 3, UiEdge::Down},
    {"Hysteria", 4, UiEdge::Up}, {"ClockBombPressurePad", 2, UiEdge::Up},
    {"weapons", 0, UiEdge::Up}, {"titlePlayerMenu", 0, UiEdge::Up},
    {"upgradePrompt", 0, UiEdge::Up}, {"HobbyHorse", 1, UiEdge::Up},
    {"Gryphon", 1, UiEdge::Up}, {"SideScrollingShooter", 0, UiEdge::Up},
    {"MusicChallenge", 0, UiEdge::Up}, {"BlockPuzzel", 1, UiEdge::Up}
};
const AssetInfo& info(UiAsset a) { return assets[static_cast<unsigned>(a)]; }

// Frame one is tick zero. The fixed movie clock exposes floor(tick*1000/30)
// ms. Use the same integer conversion at both ends of a tween. All controller
// durations are integer multiples of 100 ms and end at an exact tick offset.
static_assert(std::size(assets) == unsigned(UiAsset::Count));
constexpr uint64_t fade_ticks = 15, page_delay = 6, exit_alpha_ticks = 30;

constexpr const char* weapon_levels[] = {
    "GetVorpalBladeLevel", "GetEyeStaffLevel", "GetHobbyHorseLevel", "GetTeaPotLevel"
};
constexpr int max_weapon_level = 4;
constexpr uint64_t weapon_select_ticks = 10, weapon_confirm_ticks = 22;
constexpr uint64_t weapon_success_ticks = 40, weapon_close_ticks = 8;
constexpr uint64_t title_select_ticks = 27;

int direction(int code) {
    if (code == 37 || code == 65 || code == 38 || code == 87) return -1;
    if (code == 39 || code == 68 || code == 40 || code == 83) return 1;
    return 0;
}

float progress(uint64_t elapsed, uint64_t duration) {
    return float(std::min(elapsed, duration)) / float(duration);
}

int integer(const UiValue& value, int fallback = 0) {
    if (const auto* n = std::get_if<int32_t>(&value)) return *n;
    if (const auto* n = std::get_if<float>(&value); n && *n > -2147483648.f && *n < 2147483648.f)
        return int(*n);
    return fallback;
}

bool boolean(const UiValue& value, bool fallback) {
    if (const auto* b = std::get_if<bool>(&value)) return *b;
    return integer(value, fallback) != 0;
}

void remove_id(std::vector<UiMovie>& vector, UiMovie id) {
    vector.erase(std::remove(vector.begin(), vector.end(), id), vector.end());
}

} // namespace

UiAsset ui_asset(std::string_view name) {
    if (name == "Float") name = "FloatCycle";
    for (unsigned i = 1; i < std::size(assets); ++i)
        if (name == assets[i].name) return UiAsset(i);
    return UiAsset::Unknown;
}

const char* ui_asset_name(UiAsset asset) { return info(asset).name; }

void UiRuntime::record(UiMovie id, const char* event, std::initializer_list<UiValue> args) {
    ++event_count_;
    auto scalar = [&](auto v) { events_.update(&v, sizeof v); };
    auto string = [&](std::string_view s) {
        scalar(uint32_t(s.size()));
        events_.update(s.data(), s.size());
    };
    scalar(tick_);
    scalar(id);
    string(event);
    scalar(uint8_t(args.size()));
    for (const UiValue& value : args) {
        scalar(uint8_t(value.index()));
        if (auto* b = std::get_if<bool>(&value)) scalar(uint8_t(*b));
        if (auto* n = std::get_if<int32_t>(&value)) scalar(*n);
        if (auto* n = std::get_if<float>(&value)) scalar(*n);
        if (auto* s = std::get_if<std::string>(&value)) string(*s);
    }
}

UiValue UiRuntime::send(UiMovie id, const char* name, std::initializer_list<UiValue> args,
                          UiChannel channel) {
    record(id, channel == UiChannel::Command ? "FSCommand" : "ExternalInterface");
    record(id, name, args);
    return receiver_ ? receiver_(id, channel, name, args) : UiValue{};
}

bool UiRuntime::open(UiMovie id, UiAsset asset, bool focused, bool capture, std::string_view identity) {
    if (!id || asset == UiAsset::Unknown) return false;
    if (movies_.count(id)) return true;
    Movie m;
    m.asset = asset;
    m.page = info(asset).pages ? 1 : 0;
    movies_.emplace(id, m);
    layers_.push_back(id);
    record(id, "OpenMovie", {int32_t(asset), std::string(identity)});
    if (focused || capture) focus(id, focused, capture);
    if (info(asset).pages && asset != UiAsset::Gryphon && asset != UiAsset::BlockPuzzleTutorial) send(id, "PlayWeaponPickupSound");
    return true;
}

bool UiRuntime::close(UiMovie id) {
    if (!movies_.erase(id)) return false;
    remove_id(focus_, id);
    remove_id(layers_, id);
    record(id, "CloseMovie");
    return true;
}

bool UiRuntime::focus(UiMovie id, bool focused, bool capture) {
    auto it = movies_.find(id);
    if (it == movies_.end()) return false;
    auto& m = it->second;
    if (m.focused == focused && m.capture == capture &&
        ((!focused && !capture) || (!focus_.empty() && focus_.back() == id))) return true;
    m.focused = focused;
    m.capture = capture;
    remove_id(focus_, id);
    if (focused || capture) focus_.push_back(id);
    if (!focused && !capture && m.asset == UiAsset::Journal) { m.page = 0; m.closing = false; }
    record(id, "SetFocus", {focused, capture});
    return true;
}

bool UiRuntime::pause(UiMovie id, bool paused) {
    auto it = movies_.find(id);
    if (it == movies_.end()) return false;
    if (it->second.paused != paused) record(id, "PauseMovie", {paused});
    it->second.paused = paused;
    return true;
}

bool UiRuntime::movie_command(UiMovie id, const char* command, std::string argument) {
    auto it = movies_.find(id);
    if (it == movies_.end()) return false;
    const auto& m = it->second;
    if (m.asset == UiAsset::MusicChallenge && !m.puzzle_started &&
        (std::string_view(command) == "Pass1Success" || std::string_view(command) == "Pass2Success"))
        return false;
    return boolean(send(id, command, {std::move(argument)}, UiChannel::Command), false);
}

bool UiRuntime::set_variable(UiMovie id, std::string_view name, int32_t value) {
    auto it = movies_.find(id);
    if (it == movies_.end() || it->second.asset != UiAsset::BoatHud) return false;
    if (name.substr(0, 6) == "_root.") name.remove_prefix(6);
    auto& pending = it->second.boat_pending;
    if (name == "HPCurrent") pending.hp = value;
    else if (name == "HPMax") pending.max_hp = value;
    else if (name == "Score") pending.score = value;
    else return false;
    record(id, std::string(name).c_str(), {value});
    return true;
}

const UiBoatHud* UiRuntime::boat_hud(UiMovie id) const {
    auto it = movies_.find(id);
    return it != movies_.end() && it->second.asset == UiAsset::BoatHud
        ? &it->second.boat_published : nullptr;
}

bool UiRuntime::invoke(UiMovie id, std::string_view method, const UiValue& arg,
                       const UiValue& second) {
    auto it = movies_.find(id);
    if (it == movies_.end()) return false;
    Movie& m = it->second;
    if (method.substr(0, 6) == "_root.") method.remove_prefix(6);
    if (m.asset == UiAsset::MusicChallenge && method == "StartPuzzle") {
        m.puzzle_started = true;
        record(id, "StartPuzzle");
        return true;
    }
    if (m.asset == UiAsset::BoatHud && method == "Update") {
        m.boat_published = m.boat_pending;
        record(id, "Update");
        return true;
    }
    if (m.asset == UiAsset::WeaponFound && method == "found" && !m.closing) {
        const auto* variant = std::get_if<std::string>(&arg);
        if (!variant || variant->size() != 1 || (*variant)[0] < '1' || (*variant)[0] > '4')
            return false;
        m.page = (*variant)[0] - '0';
        m.entered = m.age;
        record(id, "found", {arg});
        send(id, "PlayWeaponPickupSound");
        return true;
    }
    if (m.asset == UiAsset::Journal && method == "openMenu") {
        m.page = 1;
        m.selection = 0;
        m.entered = m.age;
        record(id, "openMenu");
        return true;
    }
    if (m.asset == UiAsset::Title) {
        if (method == "showRoot" && m.title == Movie::Title::Hidden) {
            m.title = Movie::Title::Select;
            m.page = 1;
            m.entered = m.age;
            m.menu_deadline = m.age + title_select_ticks;
            m.continue_enabled = boolean(query(id, "HaveLastCheckpointFile"), false);
            m.select_continue = m.continue_enabled;
            focus(id, true, true);
            record(id, "showRoot", {m.continue_enabled});
            return true;
        }
        // The cooked StartNewGame receiver calls back once saving/loading
        // is clear. A repeated acknowledgement keeps the first deadline.
        if (method == "page_0.card_2.newGame" && m.title == Movie::Title::Start) {
            if (!m.new_game_due) m.new_game_due = m.age + 37;
            return true;
        }
        return false;
    }
    if (m.asset != UiAsset::Hud) return false;
    if (method == "showBlockPuzzleLeftStep") {
        const auto* steps = std::get_if<int32_t>(&arg);
        if (!steps) return false;
        m.hud.block_puzzle_steps = *steps;
        record(id, "showBlockPuzzleLeftStep", {arg});
        return true;
    }
    if (method == "HysteriaReady" || method == "CancelHysteriaReady") {
        m.hud.hysteria_ready = method == "HysteriaReady";
        record(id, std::string(method).c_str());
        return true;
    }
    if (method == "HysteriaInto" || method == "HysteriaOut") {
        m.hud.hysteria_ready = false;
        m.hud.hysteria_active = method == "HysteriaInto";
        m.hud.hysteria_count = m.hud.hysteria_active ? 360 : 0;
        const auto* duration = std::get_if<float>(&arg);
        m.hud.hysteria_duration = m.hud.hysteria_active && duration ? *duration : 0.f;
        if (m.hud.hysteria_active) record(id, "HysteriaInto", {arg});
        else record(id, "HysteriaOut");
        return true;
    }
    if (method == "CancelHysteriaCount") {
        m.hud.hysteria_count = integer(arg, m.hud.hysteria_count);
        record(id, "CancelHysteriaCount", {arg});
        return true;
    }
    if (method == "showDeath") {
        // The cooked HUD has already called SetFocus(true, true). Keep the
        // choice explicit and forward it to its real ExternalInterface.
        m.death_dialog = true;
        record(id, "showDeath");
        return true;
    }
    if (method == "notifyUIUpgradeHealth") {
        // The cooked HUD passes no arguments to this ActionScript method.
        // Re-query the live pawn through the same HUD interface used at open.
        refresh_health(id);
        record(id, "notifyUIUpgradeHealth");
        return true;
    }
    if (method == "UpdateAliceHealth") {
        if (std::holds_alternative<std::monostate>(arg)) refresh_health(id);
        else {
            m.hud.health = integer(arg);
            m.hud.health_max = integer(second);
            record(id, "UpdateAliceHealth", {arg, second});
        }
        return true;
    }
    if (method == "UpdateTeeth") {
        int teeth = integer(arg, -1);
        if (teeth < 0) teeth = query_int(id, "getTeethNumber");
        auto current = movies_.find(id);
        if (current == movies_.end()) return false;
        current->second.hud.teeth = teeth;
        record(id, "UpdateTeeth", {int32_t(teeth)});
        return true;
    } else if (method == "changeWeapon") {
        m.hud.weapon = integer(arg, -1);
    } else if (method == "hideHUD" || method == "Hide" || method == "showHUD") {
        m.hud.visible = method == "showHUD" || (method == "Hide" && !boolean(arg, true));
    } else if (method == "ChangeAliceEnvironment") {
        m.hud.london = boolean(arg, false);
    } else if (method == "weaponUpgrade" && m.upgrade == Movie::Upgrade::Inactive) {
        m.upgrade = Movie::Upgrade::Prompt;
        m.first_purchased = false;
        m.selection = 0;
        focus(id, true, true);
        send(id, "setFocus", {true, true});
    } else {
        return false;
    }
    record(id, std::string(method).c_str(), {arg});
    return true;
}

UiValue UiRuntime::query(UiMovie id, const char* name, std::initializer_list<UiValue> args) {
    return receiver_ ? receiver_(id, UiChannel::External, name, args) : UiValue{};
}

int UiRuntime::query_int(UiMovie id, const char* name) {
    return integer(query(id, name));
}

void UiRuntime::refresh_health(UiMovie id) {
    const int health = query_int(id, "getAliceHealth");
    const int maximum = query_int(id, "getAliceHealthMax");
    auto it = movies_.find(id);
    if (it == movies_.end()) return;
    it->second.hud.health = health;
    it->second.hud.health_max = maximum;
    record(id, "UpdateAliceHealth", {int32_t(health), int32_t(maximum)});
}

UiMovie UiRuntime::focused() const {
    for (auto it = focus_.rbegin(); it != focus_.rend(); ++it)
        if (movies_.at(*it).focused) return *it;
    return 0;
}

bool UiRuntime::captures() const {
    return !focus_.empty() && movies_.at(focus_.back()).capture;
}

int UiRuntime::page(UiMovie id) const {
    const auto it = movies_.find(id);
    return it == movies_.end() ? 0 : it->second.page;
}

bool UiRuntime::listening(UiMovie id) const {
    const auto it = movies_.find(id);
    if (it == movies_.end()) return false;
    const auto& m = it->second;
    return m.page && (info(m.asset).pages || m.asset == UiAsset::WeaponFound) &&
           !m.closing && m.age - m.entered >= fade_ticks;
}

bool UiRuntime::key(UiEdge edge, int code) {
    const UiMovie id = focused();
    const bool captured = captures();
    if (!id) return captured;
    Movie& m = movies_.at(id);
    if (m.death_dialog) {
        if (edge == UiEdge::Up && code == 13) {
            m.death_dialog = false;
            send(id, "deathRestartGame");
        }
        return true;
    }
    if (m.upgrade != Movie::Upgrade::Inactive) return upgrade_key(id, m, edge, code);
    if (m.asset == UiAsset::Title) return title_key(id, m, edge, code);
    if (m.asset == UiAsset::Journal && m.page && edge == UiEdge::Up &&
        !m.closing && m.age - m.entered >= fade_ticks) {
        if (code == 27 || code == 8) {
            m.closing = true;
            m.exited = m.age;
            record(id, "JournalBack");
        } else if (const int step = direction(code)) {
            m.selection = (m.selection + step + 5) % 5;
            record(id, "JournalSelection", {int32_t(m.selection)});
        } else if (code == 13 && notice_) {
            constexpr const char* deferred[] = {
                "Journal weapon upgrades are available through the HUD tutorial",
                "Journal Memories are deferred", "Journal settings are deferred",
                "Journal restart is deferred", "Journal return to title is deferred"
            };
            notice_(deferred[m.selection]);
        }
        return true;
    }
    const auto& spec = info(m.asset);
    if (!listening(id) || edge != spec.edge || (code != 13 && code != 27)) return captured;
    if (code == 13 && m.page < spec.pages) {
        m.previous = m.page++;
        m.page_changed = m.age;
        record(id, "Page", {int32_t(m.page)});
        send(id, "PlaySound", {std::string("SelectSound")});
    } else {
        m.closing = true;
        m.exited = m.age;
        if (spec.pages) send(id, "PlaySound", {std::string("SelectBackSound")});
        send(id, "onClose", {std::string()}, UiChannel::Command);
    }
    return true;
}

void UiRuntime::refresh_upgrade(UiMovie id, Movie& m) {
    m.level = query_int(id, weapon_levels[m.selection]);
    m.balance = query_int(id, "getTeethNumber");
    m.cost = m.level > 0 && m.level < max_weapon_level
        ? integer(query(id, "getWeaponUpgradeXp", {int32_t(m.selection), int32_t(m.level + 1)}), -1)
        : -1;
}

bool UiRuntime::upgrade_key(UiMovie id, Movie& m, UiEdge edge, int code) {
    using Upgrade = Movie::Upgrade;
    if (m.upgrade == Upgrade::Prompt && edge == UiEdge::Down && code == 13) {
        m.upgrade = Upgrade::Fading;
        m.menu_deadline = m.age + fade_ticks;
        record(id, "WeaponUpgradeAccepted");
        send(id, "pauseGame", {true});
        return true;
    }
    if (m.age < m.menu_deadline) return true;
    if (m.upgrade == Upgrade::Select && edge == UiEdge::Down) {
        if (const int step = direction(code)) {
            // The first-upgrade prompt locks the selector until its purchase.
            if (!m.first_purchased) return true;
            m.selection = (m.selection + step + 4) % 4;
            refresh_upgrade(id, m);
            record(id, "WeaponSelection", {int32_t(m.selection)});
        } else if (code == 13) {
            refresh_upgrade(id, m);
            if (m.cost > 0 && m.balance >= m.cost) {
                m.upgrade = Upgrade::Confirm;
                m.menu_deadline = m.age + weapon_confirm_ticks;
                send(id, "PlaySound", {std::string("SelectSound")});
            }
        }
        return true;
    }
    if (edge != UiEdge::Up) return true;
    if (m.upgrade == Upgrade::Confirm && code == 13) {
        const int offered_level = m.level, offered_cost = m.cost;
        refresh_upgrade(id, m);
        if (m.level == offered_level && m.cost == offered_cost &&
            m.cost > 0 && m.balance >= m.cost) {
            const int32_t id_arg = m.selection, level = m.level + 1, remaining = m.balance - m.cost;
            m.level = level;
            m.balance = remaining;
            m.first_purchased = true;
            m.upgrade = Upgrade::Purchased;
            m.menu_deadline = m.age + weapon_success_ticks;
            send(id, "PlaySound", {std::string("SelectSound")});
            send(id, "PlaySound", {std::string("UpgradeWeaponSuccessSound")});
            send(id, "upgradeWeapon", {id_arg, level});
            send(id, "setTeethNumber", {remaining});
        } else {
            m.upgrade = Upgrade::Select;
        }
    } else if (m.upgrade == Upgrade::Confirm && code == 27) {
        m.upgrade = Upgrade::Select;
        m.menu_deadline = m.age + weapon_close_ticks;
        send(id, "PlaySound", {std::string("SelectBackSound")});
    } else if (m.upgrade == Upgrade::Select && code == 27) {
        m.upgrade = Upgrade::Exit;
        m.menu_deadline = m.age + weapon_close_ticks;
        send(id, "PlaySound", {std::string("SelectBackSound")});
    }
    return true;
}

void UiRuntime::finish_weapon_tutorial(UiMovie id) {
    auto it = movies_.find(id);
    if (it == movies_.end() || it->second.upgrade != Movie::Upgrade::Exit) return;
    it->second.upgrade = Movie::Upgrade::Inactive;
    send(id, "pauseGame", {false});
    send(id, "onWeaponTutorialClose", {std::string()}, UiChannel::Command);
    send(id, "finishFirstWeaponUpgrade");
    focus(id, false, false);
}

bool UiRuntime::title_key(UiMovie id, Movie& m, UiEdge edge, int code) {
    using Title = Movie::Title;
    if (edge != UiEdge::Up || m.age < m.menu_deadline) return true;
    if (m.title == Title::Select && direction(code) && m.continue_enabled) {
        m.select_continue = !m.select_continue;
        record(id, "TitleSelection", {m.select_continue});
        return true;
    }
    if (code == 27 && (m.title == Title::Difficulty || m.title == Title::Gamma || m.title == Title::Invert)) {
        m.title = Title::Select;
        m.page = 1;
        return true;
    }
    if (code != 13) return true;
    switch (m.title) {
    case Title::Select:
        if (m.select_continue && boolean(query(id, "HaveLastCheckpointFile"), false)) {
            m.title = Title::Continue;
            m.menu_deadline = m.age + 8;
        } else if (!m.select_continue) {
            m.title = Title::Difficulty;
            m.page = 2;
            m.menu_deadline = m.age + 16;
        } else {
            m.continue_enabled = m.select_continue = false;
            return true;
        }
        break;
    case Title::Difficulty:
        m.title = Title::Gamma;
        m.menu_deadline = m.age + 1;
        break;
    case Title::Gamma:
        m.title = Title::Invert;
        break;
    case Title::Invert:
        m.title = Title::Start;
        m.menu_deadline = m.age + 6;
        break;
    default:
        return true;
    }
    send(id, "PlaySound", {std::string("SelectSound")});
    return true;
}

bool UiRuntime::gameplay_paused() const {
    for (UiMovie id : focus_) {
        const auto& m = movies_.at(id);
        if ((m.asset == UiAsset::Journal && m.page) ||
            m.upgrade >= Movie::Upgrade::Fading) return true;
    }
    return false;
}

void UiRuntime::advance(UiMovie id) {
    auto it = movies_.find(id);
    if (it == movies_.end() || it->second.paused) return;
    Movie& m = it->second;
    ++m.age;
    if (m.asset == UiAsset::Journal && m.closing && m.age - m.exited == 3) {
        m.page = 0;
        m.closing = false;
        send(id, "continueGame");
        return;
    }
    if (m.closing && m.age - m.exited == fade_ticks) {
        // The script receiver can close the instance synchronously.
        send(id, "close", {true});
        close(id);
        return;
    }
    using Upgrade = Movie::Upgrade;
    if (m.upgrade == Upgrade::Fading && m.age == m.menu_deadline) {
        m.upgrade = Upgrade::Select;
        m.menu_deadline = m.age + weapon_select_ticks;
        refresh_upgrade(id, m);
        record(id, "FirstUpgrade");
    } else if (m.upgrade == Upgrade::Purchased && m.age == m.menu_deadline) {
        m.upgrade = Upgrade::Select;
        refresh_upgrade(id, m);
    } else if (m.upgrade == Upgrade::Exit && m.age == m.menu_deadline) {
        finish_weapon_tutorial(id);
        return;
    }
    using Title = Movie::Title;
    if (m.title == Title::Start) {
        if (m.new_game_due && m.age == m.new_game_due) {
            m.title = Title::Dispatched;
            send(id, "startNewGame", {std::string()}, UiChannel::Command);
        } else if (m.age == m.menu_deadline) {
            m.menu_deadline += 6;
            send(id, "StartNewGame");
        }
        return;
    }
    if (m.title == Title::Continue && m.age == m.menu_deadline) {
        m.title = Title::Dispatched;
        send(id, "continueGame");
        return;
    }
    if (m.asset == UiAsset::Hud && m.age == 1) refresh_health(id);
}

void UiRuntime::tick() {
    perf::RootZone<perf::RootUi> root;
    ++tick_;
    tick_ids_.assign(layers_.begin(), layers_.end());
    for (UiMovie id : tick_ids_) advance(id);
}

std::vector<UiView> UiRuntime::views() const {
    std::vector<UiView> result;
    result.reserve(layers_.size());
    for (UiMovie id : layers_) {
        const Movie& m = movies_.at(id);
        if (m.asset == UiAsset::Hud) {
            using Upgrade = Movie::Upgrade;
            if (m.upgrade < Upgrade::Select && m.hud.visible && !m.hud.london)
                result.push_back({m.asset, 0, 0, 1, 0, 0, 1, m.hud});
            if (m.upgrade == Upgrade::Prompt || m.upgrade == Upgrade::Fading) {
                const float opacity = m.upgrade == Upgrade::Prompt ? 1.f
                    : float(m.menu_deadline - m.age) / float(fade_ticks);
                result.push_back({UiAsset::UpgradePrompt, 1, 0, opacity, 0, 0, opacity, m.hud});
            } else if (m.upgrade >= Upgrade::Select) {
                const int page = m.upgrade == Upgrade::Confirm || m.upgrade == Upgrade::Purchased ? 2 : 1;
                UiView menu{UiAsset::Weapons, page, 0, 1, 0, 0, 1, m.hud};
                menu.hud.teeth = m.balance;
                menu.selection = m.selection;
                menu.cost = m.cost;
                result.push_back(menu);
            }
            continue;
        }
        if (!m.page) continue;
        float alpha = progress(m.age - m.entered, fade_ticks);
        float slide = 0;
        if (m.closing) {
            alpha *= 1.f - progress(m.age - m.exited, exit_alpha_ticks);
            const float p = progress(m.age - m.exited, fade_ticks);
            slide = p * p;
        }
        const float base_alpha = alpha;
        float outgoing = 0;
        if (m.previous) {
            const uint64_t elapsed = m.age - m.page_changed;
            outgoing = alpha * (1.f - progress(elapsed, fade_ticks));
            alpha *= progress(elapsed > page_delay ? elapsed - page_delay : 0, fade_ticks);
        }
        UiView view{m.asset, m.page, m.previous, alpha, outgoing, slide, base_alpha, m.hud};
        view.selection = m.asset == UiAsset::Title ? int(m.select_continue) : m.selection;
        view.continue_enabled = m.continue_enabled;
        result.push_back(view);
    }
    return result;
}

} // namespace amr
