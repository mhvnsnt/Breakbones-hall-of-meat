// The menus of the player's packages on the console, for the loop of the title and the loop of a chapter alike. They hold one
// MenuDraw and give it the ui::Runtime of the open menu, or null: then it holds no memory and does nothing.
#pragma once

#include <string>
#include <utility>

#include "core/ui/ui.h"
#include "vita/me_ui_gxm.h"

namespace amr::vita {

class MenuDraw {
public:
    MenuDraw(std::string pack, const std::string& language) : pack_(std::move(pack)) {  // menus.meup, from me_cook_menus
        stream_.set_language(language);
    }

    // On the game thread, after the update of the scenes. `seconds`: the clock of the picture, for the columns.
    void stage(ui::Runtime* menu, float seconds);
    // After Renderer::wait_previous_frame, beside the flush of the HUD. The first menu takes the memory, the last one gives it back.
    // False: this menu cannot be drawn, see error(); the caller shows ours. It is tried again when another menu opens.
    bool flush(Renderer& renderer);
    void close(Renderer& renderer);  // before the end of the renderer, the previous frame retired

    const std::string& error() const { return error_; }
    const MeUiGxm::Counts& counts() const { return stream_.counts(); }

private:
    std::string pack_, error_;
    ui::DrawList list_;
    MeUiGxm stream_;
    bool open_ = false, failed_ = false;
};

}  // namespace amr::vita
