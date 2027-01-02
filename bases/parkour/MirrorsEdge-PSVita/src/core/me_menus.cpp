#include "core/me_menus.h"

#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <stdexcept>

#include "core/activation_timing.h"
#include "core/kismet.h"
#include "core/me_campaign.h"
#include "core/me_films.h"
#include "core/me_world.h"
#include "core/me_texts.h"
#include "core/me_hud.h"
#include "core/player.h"
#include "core/ui/base.h"
#include "core/ui/data.h"
#include "core/ui/loading_words.h"
#include "core/ui/shelf.h"
#include "core/vm.h"
#include "core/world.h"
#ifdef __vita__
#include "core/vita_paths.h"
#endif

namespace amr {

bool me_real_menus = false;
size_t (*me_menu_room)() = nullptr;
std::vector<std::string> me_menu_folders;
MeFilms* me_films = nullptr;
uint32_t (*me_loading_clock)() = nullptr;

namespace {

constexpr const char* kTutorialMap = "tutorial_p";
// The pause with a page of its options takes 2.1 MB on the host; the rest is for the game (docs/engine/perf-menu-shelf.md).
constexpr size_t kPauseRoom = 3u << 20;

const struct { uint32_t bit; const char* key; } kKeys[] = {
    {MeMenuPad::Cross, "XboxTypeS_A"},      {MeMenuPad::Circle, "XboxTypeS_B"},
    {MeMenuPad::Square, "XboxTypeS_X"},     {MeMenuPad::Triangle, "XboxTypeS_Y"},
    {MeMenuPad::Up, "XboxTypeS_DPad_Up"},   {MeMenuPad::Down, "XboxTypeS_DPad_Down"},
    {MeMenuPad::Left, "XboxTypeS_DPad_Left"}, {MeMenuPad::Right, "XboxTypeS_DPad_Right"},
    {MeMenuPad::L, "XboxTypeS_LeftShoulder"}, {MeMenuPad::R, "XboxTypeS_RightShoulder"},
    {MeMenuPad::Start, "XboxTypeS_Start"},  {MeMenuPad::Select, "XboxTypeS_Back"}};

// Without the films of the converter a film is over as soon as it starts.
struct FilmsAreOver final : BinkMovieBackend {
    bool start(const std::string&) override { return true; }
    bool playing() override { return false; }
    void stop() override {}
} films_are_over;

}  // namespace

// UEngine::Exec: START and OPEN take an address, a map and its options cut by '?'.
MeMenuOrder me_menu_order(const std::string& command) {
    MeMenuOrder order;
    const auto space = command.find(' ');
    const auto word = NameTable::lower(command.substr(0, space));
    if (word.empty()) return order;
    using Go = MeMenuOrder::Go;
    if (word == "quit" || word == "exit") return order.go = Go::Quit, order;
    if (word == "disconnect") return order.go = Go::MainMenu, order;
    order.go = Go::Unknown;
    if ((word != "start" && word != "open") || space == std::string::npos) return order;
    const auto address = command.substr(space + 1);
    const auto first = address.find('?');
    const auto map = NameTable::lower(address.substr(0, first));
    if (first != std::string::npos) order.options = address.substr(first);
    for (size_t at = first; at != std::string::npos;) {
        const auto end = address.find('?', at + 1);
        const auto option = address.substr(at + 1, end == std::string::npos ? end : end - at - 1);
        const auto equal = option.find('=');
        const auto name = NameTable::lower(option.substr(0, equal));
        if (name == "loadcheckpoint" && equal != std::string::npos) order.checkpoint = option.substr(equal + 1);
        if (name == "playcutscenemovie") order.opening_film = true;
        at = end;
    }
    order.map = map;
    if (map == "tdmainmenu") return order.go = Go::MainMenu, order;
    if (map == kTutorialMap) return order.go = Go::Play, order;
    const auto* chapter = campaign::chapter_for_map(map);
    const bool ours = chapter && me_chapter_for_id(chapter->id, order.chapter);
    if (!map.empty()) order.go = ours ? Go::Play : Go::Absent;
    return order;
}

std::vector<std::string> me_menu_packages(bool title) {
    std::vector<std::string> names = {"EngineFonts", "DefaultUISkin", "UI_Fonts_Final", kMeMenuSounds, "UI_Skins", "TdUIResources"};
    // Every map of the story holds a copy of its pause, and TdGame one of all the options, as the PC program loads them.
    if (title) names.insert(names.end(), {"TdUI", "TdUI_FrontEnd", "TdUI_InGame", "TdUI_InGame_Tutorial", "TdUI_Options"});
    names.insert(names.end(), {"UI_Fonts_PS3", "UI_Menus"});
    if (title) names.insert(names.end(), {"TdUI_FrontEnd_TimeTrial", "TdUIResources_CheckpointImages", "TdMenuContent"});
    return names;
}

bool me_menu_package(const std::string& name) {
    if (!me_real_menus) return false;
    const auto names = me_menu_packages(false);
    return std::find(names.begin(), names.end(), name) != names.end();
}

std::vector<std::string> me_menu_paths(const std::string& data, const std::string& language) {
    auto folders = me_menu_folders;  // explicit host overrides
    const auto add = [&](const std::string& path) {
        if (std::find(folders.begin(), folders.end(), path) == folders.end()) folders.push_back(path);
    };
    if (!language.empty()) add(data + "/menus/" + language);
    add(data + "/menus");
    add(data + "/plain");
    return folders;
}

void add_me_menu_packages(Linker& linker, const std::string& data, const std::string& language) {
    const auto folders = me_menu_paths(data, language);
    for (const auto& name : me_menu_packages(false)) {
        const auto& there = linker.packages();
        if (std::any_of(there.begin(), there.end(), [&](const auto& p) { return p->name() == name; })) continue;
        std::unique_ptr<Package> package;
        std::string why;
        for (const auto& folder : folders) {
            std::string error;
            const auto path = folder + "/" + name + ".upk";
            package = Package::load_file(path, Package::Mode::kStream, &error);
            if (package) break;
            if (!why.empty()) why += ", ";
            if (error.find(path) == std::string::npos) why += path + ": ";
            why += error;
        }
        if (!package && name == kMeMenuSounds) continue;
        if (!package || !package->summary().is_me()) throw std::runtime_error("menus: " + name + ": expected v536/43 " + why);
        linker.add_package(std::move(package));
    }
}

void release_me_packages(Linker& linker, SceneUse use) {
    for (const auto& package : linker.packages())
        if (!me_menu_package(package->name())) package->release_bytes();
        else if (ui::menu_shelf) package->rest();
    if (use == SceneUse::Seldom) ui::shelve_scenes(linker);
}

MeMenus::MeMenus(World& world, Vm& vm, LocalPlayer& player) : world_(world), vm_(vm), player_(player) {}

MeMenus::~MeMenus() {
    if (me_vita_settings) me_vita_settings->input({}, false, {});
    if (auto* kismet = world_.kismet()) kismet->interface_action = nullptr;
    if (runtime_) ui::stop_data(*runtime_);  // the save, the styles of this skin and the runtime of the natives
    if (me_films) me_films->stop();
}

bool MeMenus::start(MeProfile* profile, const std::string& save_dir, std::string& error) {
    auto* object = player_.make_object(&error);
    if (!object) return false;
    runtime_ = std::make_unique<ui::Runtime>(world_, vm_);
    auto& r = *runtime_;
    r.impl().player = object;
    r.films = me_films ? static_cast<BinkMovieBackend*>(me_films) : &films_are_over;
    r.impl().player_logs_in = true;
    ui::set_save(r, profile, save_dir);
    if (!r.start(&error)) return false;
    r.command = [this](const std::string& text) {
        const auto order = me_menu_order(text);
        if (order.go == MeMenuOrder::Go::Unknown) vm_.log().push_back("interface: nothing to start for " + text);
        else order_ = order;
    };
    r.impl().pressed = [this](std::vector<Name>& keys) {
        for (const auto& key : kKeys)
            if (down_ & key.bit) keys.push_back(names().make(key.key));
    };
    // A level opens scenes too: the map of the menus has the one of the title in its own sequence.
    if (auto* kismet = world_.kismet()) kismet->interface_action = [this](Object* op) { return ui::level_action(*runtime_, op); };
    // The client of the PC repeats a button that stays down (BaseEngine.ini, WinDrv.WindowsClient).
    const auto number = [&](const char* name, float& to) {
        if (const auto* line = ui::engine_setting(r, "WinDrv.WindowsClient", name)) to = float(std::atof(line->value.c_str()));
    };
    number("InitialButtonRepeatDelay", first_repeat_);
    number("ButtonRepeatDelay", next_repeat_);
    return true;
}

void MeMenus::save_memory() {
    save_memory_ = true;
    runtime_->impl().scene_wanted = [this] {
        std::string why;
        if (!skins_.take_out(vm_.linker(), why)) vm_.log().push_back("interface: " + why);
    };
    put_skins_away();
}

void MeMenus::put_skins_away() {
    if (save_memory_ && !scene_open() && !world_.get_object(runtime_->client, "DiskAccessScene"))
        skins_.put_away(vm_.linker(), me_menu_package);
}

void MeMenus::login() {
    if (auto* controller = player_.controller()) world_.set_object(controller, "OnlinePlayerData", store("OnlinePlayerData"));
}

Object* MeMenus::store(const char* name) const { return ui::find_store(runtime_->stores, name); }

bool MeMenus::open(const std::string& scene, std::string& error) {
    auto* source = vm_.linker().find(scene);
    Object* opened = nullptr;
    if (source && runtime_->open(source, 0, &opened) && opened) return true;
    error = source ? scene + " did not open" : "no scene " + scene;
    return false;
}

bool MeMenus::scene_open() const { return apt::property(runtime_->client, "ActiveScenes").array().num > 0; }

bool MeMenus::hint_open() const {
    const auto scenes = apt::property(runtime_->client, "ActiveScenes").array();
    auto* top = scenes.num ? static_cast<Object**>(scenes.data)[scenes.num - 1] : nullptr;
    return top && apt::is_a(top, "TdUIScene_SplashHint");
}

// WorldInfo.Pauser: the scripts ask GameInfo.SetPause for it when a scene wants the game to stand still.
bool MeMenus::paused() const {
    auto* info = world_.world_info();
    return info && world_.get_object(info, "Pauser");
}

// What the bindings of the game give to these two keys: OnRelease PauseGame, and OnRelease SkipCutscene |
// OnRelease OpenIngameMenu.
void MeMenus::game_button(uint32_t bit) {
    auto* controller = player_.controller();
    if (!controller) return;
    if (const size_t room = me_menu_room ? me_menu_room() : SIZE_MAX; room < kPauseRoom && !scene_open()) {
        plain_pause_ = bit == MeMenuPad::Start;
        notes_.push_back("no room for the pause: " + std::to_string(room) + " bytes free, needs " + std::to_string(kPauseRoom));
        return;
    }
    if (bit == MeMenuPad::Start) world_.event(controller, "PauseGame");
    if (bit == MeMenuPad::Select) {
        world_.event(controller, "SkipCutscene");
        world_.event(controller, "OpenIngameMenu");
    }
}

void MeMenus::button(uint32_t bit, bool down) {
    const auto* key = std::find_if(std::begin(kKeys), std::end(kKeys), [&](const auto& k) { return k.bit == bit; });
    if (!down && me_films) me_films->released(bit);  // the scene hears it too: it still thinks that its film plays
    const bool used = runtime_->key(names().make(key->key), down ? ui::KeyEvent::Pressed : ui::KeyEvent::Released, 1.f, 0.f);
    if (down && used) taken_ |= bit;
    if (!down && !used && !(taken_ & bit)) game_button(bit);
    if (!down) taken_ &= ~bit;
}

bool me_extra_chapter(MeChapterPolicy policy, const std::string& field, uint32_t installed, int row) {
    return policy == MeChapterPolicy::InstalledChaptersOnly && ui::same_text(field, "TdMaps") &&
           row >= 0 && row < 32 && (installed & (1u << row));
}

void MeVitaSettings::bind(MeProfile* player, const std::string& dir, std::vector<MeHudLanguage> languages) {
    *this = {};
    profile = player;
    directory_ = dir;
    languages_ = std::move(languages);
    if (profile) {
        refresh();
        const auto status = me_save_status(dir);
        if (status.recovered) {
            notice = me_letters(me_text(MeText::Recovered, profile->language));
            notice_seconds = 4.f;
        }
    }
}

void MeVitaSettings::refresh() {
    const auto text = [&](MeText id) { return me_letters(me_text(id, profile->language)); };
    title = text(MeText::VitaSettings);
    badge = U"[SELECT] " + title;
    labels[0] = text(MeText::Graphics);
    labels[1] = text(MeText::Language);
    labels[2] = text(MeText::Updates);
    labels[3] = text(MeText::Back);
    values[0] = profile->perf_mode == MePerfMode::Quality30 ? U"30 FPS" : text(MeText::Unlocked);
    values[1] = me_letters(me_language_name(profile->language));
    other_language_label_ = text(MeText::TitleOnly);
    if (language_locked) values[1].swap(other_language_label_);
    values[2] = text(profile->check_updates ? MeText::On : MeText::Off);
    failure = text(MeText::SaveFailed);
}

void MeVitaSettings::scene_changed(std::string_view scene, bool film) {
    const int page = same_name(scene, "TdMainMenu") ? 1 : same_name(scene, "TdSPPause") ? 2 :
                     same_name(scene, "TdTutorialPause") ? 3 : 0;
    visible = profile && !film && page != 0;
    if (!visible || page != page_) open = releasing_ = false;
    page_ = page;
}

static std::string_view top_page(ui::Runtime& runtime) {
    const auto scenes = apt::property(runtime.client, "ActiveScenes").array();
    auto* top = scenes.num ? static_cast<Object**>(scenes.data)[scenes.num - 1] : nullptr;
    return top ? names().view(top->name.index) : std::string_view{};
}

bool MeVitaSettings::input(std::string_view scene, bool film, const MeMenuPad& pad) {
    using P = MeMenuPad;
    const auto pressed = pad.buttons & ~std::exchange(previous_, pad.buttons);
    scene_changed(scene, film);
    if (visible && !open && notice_seconds > 0.f) notice_seconds -= pad.dt;
    if (!visible) return false;
    if (releasing_) {
        releasing_ = pad.buttons || std::abs(pad.lx) > .25f || std::abs(pad.ly) > .25f;
        return true;
    }
    if (!open) {
        if (!(pressed & P::Select)) return false;
        if (language_locked != (page_ != 1)) values[1].swap(other_language_label_);
        language_locked = page_ != 1;
        open = true;
        row = 0;
        return true;
    }
    if ((pressed & (P::Select | P::Circle)) || (row == 3 && (pressed & P::Cross))) {
        open = false;
        releasing_ = true;
    } else if (pressed & (P::Up | P::Down)) {
        row = (row + (pressed & P::Up ? 3 : 1)) % 4;
    } else if (row != 3 && (pressed & (P::Left | P::Right | P::Cross))) {
        auto next = *profile;
        if (row == 0) {
            next.perf_mode = next.perf_mode == MePerfMode::Quality30 ? MePerfMode::Performance60 : MePerfMode::Quality30;
        } else if (row == 1) {
            const size_t count = languages_.size();
            if (language_locked || count < 2) return true;
            const size_t i = std::find(languages_.begin(), languages_.end(), next.language) - languages_.begin();
            next.language = languages_[(i + (pressed & P::Left ? count - 1 : 1)) % count];
            next.chosen_language = me_language_code(next.language);
        } else next.check_updates = !next.check_updates;
        std::string error;
        failed = !save_me_vita_options(directory_, next, error);
        if (failed && me_save_read_blocked(directory_))
            failure = me_letters(me_text(MeText::ReadFailed, profile->language));
        if (!failed) {
            *profile = std::move(next);
            refresh();
        }
    }
    return true;
}

void MeMenus::keys(const MeMenuPad& pad) {
    if (auto* panel = me_vita_settings) {
        if (panel->capture(top_page(*runtime_), me_films && me_films->playing(), pad, down_, taken_,
                           [&](uint32_t held) {
            for (const auto& key : kKeys)
                if (held & key.bit)
                    runtime_->key(names().make(key.key), ui::KeyEvent::Released, 1.f, 0.f);
        })) return;
    }
    size_t slot = 0;
    for (const auto& key : kKeys) {
        auto& left = held_[slot++];
        const bool now = pad.buttons & key.bit, before = down_ & key.bit;
        if (now != before) {
            down_ ^= key.bit;
            left = first_repeat_;
            button(key.bit, now);
        } else if (now && (left -= pad.dt) <= 0.f) {
            left = next_repeat_;
            runtime_->key(names().make(key.key), ui::KeyEvent::Repeat, 1.f, 0.f);
        }
    }
    runtime_->key(names().make("XboxTypeS_LeftX"), ui::KeyEvent::Axis, pad.lx, pad.dt);
    runtime_->key(names().make("XboxTypeS_LeftY"), ui::KeyEvent::Axis, pad.ly, pad.dt);
}

void MeMenus::step(float dt) {
    if (me_films) me_films->step(dt);
    runtime_->tick(dt);
    // A key can close the pause or start a film in this very frame.
    if (me_vita_settings)
        me_vita_settings->scene_changed(top_page(*runtime_), me_films && me_films->playing());
    note_pages();
    if (const auto loan = std::exchange(ui::last_loan, {}); loan.objects)
        notes_.push_back("scenes read: " + std::to_string(loan.objects) + " objects us=" + std::to_string(loan.us) + " for " + loan.scene);
}

// For the log: a line when a page opens and one when it closes. The messages of the training come while she runs and are no page.
void MeMenus::note_pages() {
    const auto scenes = apt::property(runtime_->client, "ActiveScenes").array();
    auto* const* list = static_cast<Object**>(scenes.data);
    if (!scenes.num && pages_.empty()) return;
    for (size_t i = pages_.size(); i-- > 0;) {
        if (std::find(list, list + scenes.num, pages_[i].first) != list + scenes.num) continue;
        notes_.push_back("real menu page closed: " + pages_[i].second);
        pages_.erase(pages_.begin() + i);
    }
    for (int32_t i = 0; i < scenes.num; ++i) {
        auto* scene = list[i];
        if (!scene || std::any_of(pages_.begin(), pages_.end(), [&](const auto& page) { return page.first == scene; })) continue;
        if (apt::is_a(scene, "TdUIScene_TutorialHUDMessage")) continue;
        // Option A applies to the entrance as well as the TdMaps rows.
        // Change only the live scene, leaving Continue and LevelsOpen alone.
        if (kMeChapterPolicy == MeChapterPolicy::InstalledChaptersOnly && me_vita_settings &&
            me_vita_settings->installed && apt::is_a(scene, "TdUIScene_MainMenu")) {
            if (auto* button = ui::find_child(*runtime_, scene, names().make("LoadLevelButton"), true)) {
                ui::event_call(*runtime_, button, "SetVisibility", {true});
                runtime_->ops(button).set_enabled(*runtime_, button, true, 0);
            }
        }
        pages_.emplace_back(scene, names().str(scene->name));
        notes_.push_back("real menu page open: " + pages_.back().second);
    }
}

void MeMenus::give_back() {
    auto& closed = runtime_->impl().closed;
    if (closed.empty() || !vm_.at_unload_safe_point()) return;
    const auto begin = activation_clock();
    ObjectSet leaving(closed.begin(), closed.end());
    for (auto* scene : closed) runtime_->impl().docking.erase(scene);
    closed.clear();
    auto& linker = vm_.linker();
    const auto removed = world_.detach_level_objects(leaving);
    linker.clear_departed({}, removed);
    linker.purge_departed();
    linker.reclaim(UINT64_MAX);
    for (const auto& package : linker.packages())
        if (ui::menu_shelf && me_menu_package(package->name())) package->rest();
    put_skins_away();
    notes_.push_back("scenes given back: " + std::to_string(removed.size()) + " objects us=" + std::to_string(activation_clock() - begin));
}

// The film of the load and what the game's script writes over it, 0x011c6040 and OnLoadLevel. The PC loads behind the film of
// the story; here the load comes after it and has a film of its own.
void MeMenus::choose_loading() {
    using Go = MeMenuOrder::Go;
    if (!me_films) return;
    if (me_films->texts().files.empty() && world_.game_config()) me_films->settings(*world_.game_config());
    // The numbers of the game go on as if nobody had asked.
    const uint32_t before = core_natives_swap_random(0);
    core_natives_swap_random(me_loading_clock ? me_loading_clock() : before);
    core_natives_random_draw();
    const std::string map = order_.go == Go::MainMenu ? "TdMainMenu" : order_.map;
    if (order_.opening_film) order_.opening_words = ui::loading_words(*runtime_, me_films->story_film(map), map);
    order_.loading_film = me_films->loading_film(map, [](int most) { return most > 0 ? 1 + int(core_natives_random_draw() >> 8) % most : 1; });
    order_.words = ui::loading_words(*runtime_, order_.loading_film, map);
    core_natives_swap_random(before);
}

MeMenuOrder MeMenus::take_order() {
    using Go = MeMenuOrder::Go;
    if (order_.go == Go::Play || order_.go == Go::MainMenu) choose_loading();
    if (order_.go == Go::Play || order_.go == Go::MainMenu || order_.go == Go::Absent) ui::leave_level(*runtime_);
    return std::exchange(order_, {});
}

}  // namespace amr
