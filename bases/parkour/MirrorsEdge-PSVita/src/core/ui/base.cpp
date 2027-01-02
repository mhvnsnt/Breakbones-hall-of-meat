// The start and the end of a session of menus.
#include "core/ui/base.h"
#include "core/ui/data.h"

#include <cstring>

namespace amr::ui {

void add_base(Runtime& r) {
    add_positions(r);
    add_states(r);
    add_navigation(r);
    add_input(r);
    add_actions(r);
    add_scenes(r);
    add_natives(r);
    add_animation(r);
    add_bindings(r);
}

// The scripts walk from the scene client up to the engine, and from there to its one player.
Object* viewport_of(Runtime& r, Object* player) {
    auto* engine = r.world.game_engine();
    auto* viewport = r.world.get_object(engine, "GameViewport");
    if (!viewport) {
        viewport = make(r, "Engine.GameViewportClient", engine);
        r.world.set_object(engine, "GameViewport", viewport);
    }
    // GameViewportClient.Init: the menus start a game, and leave it, with a command to this console.
    if (!r.world.get_object(viewport, "ViewportConsole")) {
        const auto* type = r.world.linker().find_class(get_text(engine, "ConsoleClassName"));
        r.world.set_object(viewport, "ViewportConsole", make(r, type ? type->path().c_str() : "Engine.Console", viewport));
    }
    if (player) r.world.set_object(player, "ViewportClient", viewport);
    const Property* property = nullptr;
    auto* players = reinterpret_cast<ScriptArray*>(slot(engine, "GamePlayers", &property));
    if (player && players && !players->num) {
        array_resize(*players, 1, sizeof player);
        std::memcpy(players->data, &player, sizeof player);
    }
    return viewport;
}

bool Runtime::start(std::string* error) {
    if (!bind_layout(error)) return false;
    add_base(*this);
    add_data(*this);
    add_widgets(*this);
    const auto made = [&](const char* path, Object* outer) {
        auto* type = vm.linker().find_class(path);
        if (!type) *error = std::string("no class ") + path;
        return type ? vm.new_object(type, outer, type->name) : nullptr;
    };
    auto* viewport = viewport_of(*this, impl_->player);
    if (!(interaction = made("TdGame.TdUIInteraction", viewport))) return false;
    world.set_object(viewport, "UIController", interaction);
    if (!(client = made("TdGame.TdGameUISceneClient", interaction))) return false;
    world.set_object(interaction, "SceneClient", client);
    if (const auto name = apt::property(interaction, "UISkinName"); name.data && name.property->pk == PropKind::Str) {
        const auto path = str_get(*reinterpret_cast<const ScriptArray*>(name.data));
        if (!(skin = vm.linker().find(path))) {
            *error = "no skin " + path;
            return false;
        }
        world.set_object(client, "ActiveSkin", skin);
    }
    if (!start_data(*this, impl_->player_logs_in ? nullptr : impl_->player, error)) return false;
    world.set_object(interaction, "DataStoreManager", stores);
    world.set_object(client, "DataStoreManager", stores);
    if (auto* controller = world.get_object(impl_->player, "Actor"))
        world.set_object(controller, "OnlinePlayerData", find_store(stores, "OnlinePlayerData"));
    return true;
}

}  // namespace amr::ui
