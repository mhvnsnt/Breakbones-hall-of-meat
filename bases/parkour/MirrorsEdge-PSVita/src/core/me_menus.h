// The menus of the PC game inside a running world: the interface of ui.h with the keys of this console, and the
// commands of its scripts turned into what the program starts next.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/me_save.h"
#include "core/screen_ink.h"
#include "core/ui/shelf.h"

namespace amr {

class LocalPlayer;
class Object;
class Vm;
class World;
namespace ui { class Runtime; }

// The menus of the player's packages in place of the ones of MeHud. One switch for the title and for the pause.
extern bool me_real_menus;
// Where their packages are, besides the folders of the level.
extern std::vector<std::string> me_menu_folders;
// Who plays the films of the scenes. Without one, a film is over as soon as it starts.
class MeFilms;
extern MeFilms* me_films;

// What a command of the scripts asks for: "start Edge_p?LoadCheckpoint=Edge_Start?AllowCPSaving=TRUE", "quit".
struct MeMenuOrder {
    enum class Go : uint8_t { None, Play, MainMenu, Quit, Unknown, Absent };  // Absent: a map that we do not have
    Go go = Go::None;
    MeChapter chapter = MeChapter::SP00;
    std::string map;         // lower case, "edge_p"
    std::string checkpoint;  // empty: where the chapter begins
    std::string options;     // "?..." as the game mode reads them
    bool opening_film = false;
    // For the wait that follows. Only with the films (me_films) and for an order that leaves the map.
    std::string loading_film;     // "LoadingFaith02"
    LoadingWords words;           // over that film, or over the still page
    LoadingWords opening_words;  // over the film of the story
    explicit operator bool() const { return go != Go::None; }
};
// A clock that chooses the film and the hint of a load, null: the game's own stream of numbers, for a bench.
extern uint32_t (*me_loading_clock)();
MeMenuOrder me_menu_order(const std::string& command);

// The packages that hold the skin, the fonts and the scenes, to link with the ones of a level. A level has its own scenes,
// as TdGame has the ones of the options.
std::vector<std::string> me_menu_packages(bool title);
// The sounds of the buttons. A card without them has silent menus.
constexpr const char* kMeMenuSounds = "A_HUD";
// Free bytes for the scenes of a pause, given by the program that has a limit.
extern size_t (*me_menu_room)();
// One of them, while they are in use: its pictures and fonts are read when a scene shows them, so its file stays open.
bool me_menu_package(const std::string& name);
// Both the title and a level resolve the packages against the current card and language.
std::vector<std::string> me_menu_paths(const std::string& data, const std::string& language);
// Opens them into a linker that is not linked yet, without the ones that are there already.
void add_me_menu_packages(class Linker& linker, const std::string& data, const std::string& language);
// When all is built and linked: the bytes of the packages go, and so do the scenes until one is opened (ui/shelf.h).
// The training keeps its scenes: it opens one for each message, while the player runs.
enum class SceneUse : uint8_t { Seldom, Often };
void release_me_packages(class Linker& linker, SceneUse use);

// The buttons of the console, with the bits of its pad.
struct MeMenuPad {
    enum Button : uint32_t {
        Select = 1u << 0, Start = 1u << 3, Up = 1u << 4, Right = 1u << 5, Down = 1u << 6, Left = 1u << 7,
        L = 1u << 8, R = 1u << 9, Triangle = 1u << 12, Circle = 1u << 13, Cross = 1u << 14, Square = 1u << 15
    };
    uint32_t buttons = 0;
    float lx = 0.f, ly = 0.f;  // -1 to 1, up and right are positive
    float dt = 1.f / 30.f;
};

// This exception applies only to the chapter picker. Never change record
// 1001, which also controls artwork, music and video.
enum class MeChapterPolicy { Retail, InstalledChaptersOnly };
constexpr auto kMeChapterPolicy = MeChapterPolicy::InstalledChaptersOnly;
bool me_extra_chapter(MeChapterPolicy policy, const std::string& field, uint32_t installed, int row);
constexpr bool me_bonus_unlocked(uint32_t retail, int level) {
    return (retail & (1u << (level & 31))) != 0;
}

constexpr bool should_enable_real_menus(bool old_flag, bool readable) {
    return !old_flag && readable;
}
constexpr bool me_use_retail_title(bool direct, bool opt_in, bool old, bool locked, bool pack) {
    return (!direct || opt_in) && !locked && should_enable_real_menus(old, pack);
}
constexpr bool recover_chapter_failure(bool ok, bool live_chapter, bool automated) {
    return !ok && live_chapter && !automated;
}

// Owned by the Vita application. No hook in host simulations or direct QA boots.
struct MeVitaSettings {
    void bind(MeProfile* player, const std::string& dir, std::vector<MeHudLanguage> languages);
    bool input(std::string_view scene, bool film, const MeMenuPad& pad);
    // Clear the retail key state once, including any press that predates SELECT.
    template<class Release>
    bool capture(std::string_view scene, bool film, const MeMenuPad& pad,
                 uint32_t& down, uint32_t& taken, Release release) {
        if (!input(scene, film, pad)) return false;
        const auto held = std::exchange(down, 0u);
        taken = pad.buttons;
        if (held) release(held);
        return true;
    }
    void scene_changed(std::string_view scene, bool film);
    uint32_t installed = 0;
    float notice_seconds = 0.f;
    std::u32string notice;
    bool language_locked = false;
    MeProfile* profile = nullptr;
    bool visible = false, open = false, failed = false;
    int row = 0;
    // UTF-8 conversion happens only on binding and explicit edits.
    std::u32string badge, title, labels[4], values[3], failure;
private:
    void refresh();
    std::string directory_;
    std::vector<MeHudLanguage> languages_;
    std::u32string other_language_label_;
    int page_ = 0;
    uint32_t previous_ = 0;
    bool releasing_ = false;
};
inline MeVitaSettings* me_vita_settings = nullptr;

class MeMenus {
public:
    // Before the login: the game mode and the checkpoints are data of these menus.
    MeMenus(World& world, Vm& vm, LocalPlayer& player);
    ~MeMenus();
    bool start(MeProfile* profile, const std::string& save_dir, std::string& error);
    // After the login: the controller learns its player data.
    void login();

    // One frame of the console: the keys, then the step of the world unless paused(), then the step of the scenes.
    void keys(const MeMenuPad& pad);
    void step(float dt);
    // After step, once nobody draws the frame before: frees the scenes that are closed. The PC program leaves that to its
    // next collection.
    void give_back();
    // The buttons that a scene took and that are still down. The game must not see them.
    uint32_t taken() const { return taken_; }
    bool paused() const;
    bool scene_open() const;
    // A window of the level (SeqAct_TdTriggerSplashHint) is on top: the game stands still until its button.
    bool hint_open() const;
    bool open(const std::string& scene, std::string& error);  // "TdUI_FrontEnd.TdStartScreen"
    // The last command, once.
    MeMenuOrder take_order();
    // The pause was asked for and has no room: the program shows its own. Once.
    bool take_plain_pause() { return std::exchange(plain_pause_, false); }
    // For the log. Once.
    std::vector<std::string> take_notes() { return std::exchange(notes_, {}); }

    // For a level, where the menus are closed most of the time: their skins and fonts are read when a scene opens, and
    // go when the last one has closed.
    void save_memory();

    ui::Runtime& runtime() { return *runtime_; }
    Object* store(const char* name) const;  // "TdGameData"

private:
    void choose_loading();
    void button(uint32_t bit, bool down);
    void game_button(uint32_t bit);
    void put_skins_away();
    void note_pages();

    World& world_;
    Vm& vm_;
    LocalPlayer& player_;
    std::unique_ptr<ui::Runtime> runtime_;
    ui::SkinShelf skins_;
    bool save_memory_ = false;
    MeMenuOrder order_;
    std::vector<std::string> notes_;
    std::vector<std::pair<Object*, std::string>> pages_;  // the open scenes that the log has named
    bool plain_pause_ = false;
    uint32_t down_ = 0, taken_ = 0;
    float first_repeat_ = 0.2f, next_repeat_ = 0.1f;
    float held_[16] = {};
};

}  // namespace amr
