// The title and the main menu: the map TdMainMenu with its own level script, the game mode of the menus and their scenes.
#pragma once

#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/level_collision.h"
#include "core/me_menus.h"
#include "core/me_runtime.h"
#include "core/me_world.h"
#include "core/movement.h"
#include "core/player.h"
#include "core/streaming.h"
#include "core/world.h"

namespace amr {

class MeTitle {
public:
    // `folders` hold the packages, the first one that has a name wins. "game" of `data` holds the settings of the game.
    MeTitle(const std::string& data, const std::vector<std::string>& folders, const std::string& language,
            FILE* log = nullptr, const std::function<void()>& packages_open = {});
    struct Timing {
        uint64_t config_us = 0, open_us = 0, link_us = 0, inst_us = 0, start_us = 0;
        uint64_t amb1 = 0, packages = 0;
    };
    const Timing& timing() const { return timing_; }
    ~MeTitle();
    void start(MeProfile* profile, const std::string& save_dir);
    // For the converter: writes the collision of the map, TdMainMenu.alc, into this folder. `start` reads it from `folders`.
    static void cook_collision(const std::string& data, const std::vector<std::string>& folders, const std::string& out);
    // One frame. The order is there once a menu starts a chapter or leaves the game.
    MeMenuOrder frame(const MeMenuPad& pad);

    // The camera of the player, which the sequences of the map move behind the menus.
    bool camera(PlayerCameraPOV& view) const { return player_ && player_->camera_pov(&view); }

    MeMenus& menus() { return *menus_; }
    World& world() { return *world_; }
    MeRuntime& runtime() { return runtime_; }
    const std::vector<std::string>& steps() const { return steps_; }

private:
    // The rules of the levels of this game (docs/engine/rule-one-set-of-rules-for-every-level.md): the title has no MeWorld.
    struct RetailRules {
        const bool before = retail_extent_enabled();
        RetailRules() { set_retail_extent(true); }
        ~RetailRules() { set_retail_extent(before); }
    };

    void load_collision();
    void start_streaming();
    void release_songs();
    Timing timing_;
    FILE* log_;
    RetailRules rules_;
    std::vector<std::string> folders_;
    MeRuntime runtime_;
    MeNativeState state_;
    LevelCollisionWorld collision_;
    std::unique_ptr<World> world_;
    std::unique_ptr<Streaming> streaming_;  // the small maps with the music of the menus
    std::unique_ptr<LocalPlayer> player_;
    std::unique_ptr<MeMenus> menus_;
    std::vector<std::string> steps_;
    uint32_t frames_ = 0;
};

}  // namespace amr
