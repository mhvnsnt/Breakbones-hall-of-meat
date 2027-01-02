#include "vita/me_menu_draw.h"

#include "core/ui/base.h"
#include "vita/render.h"

namespace amr::vita {

void MenuDraw::stage(ui::Runtime* menu, float seconds) {
    open_ = menu != nullptr;
    if (!open_) {
        failed_ = false;
        return;
    }
    if (failed_) return;
    list_.clear();
    menu->draw(list_);
    MeUiGxm::View view;
    view.seconds = seconds;
    view.veil = ui::background_pale(*menu);
    stream_.stage(list_, view);
}

bool MenuDraw::flush(Renderer& renderer) {
    if (!open_) {
        close(renderer);
        return true;
    }
    if (failed_) return false;
    // `init` keeps what was staged and does nothing the second time.
    if (stream_.init(renderer, pack_) && stream_.flush()) {
        renderer.me_ui = &stream_;
        return true;
    }
    error_ = stream_.error().empty() ? "the pictures of the menu cannot be placed" : stream_.error();
    close(renderer);
    failed_ = true;
    return false;
}

void MenuDraw::close(Renderer& renderer) {
    if (renderer.me_ui == &stream_) renderer.me_ui = nullptr;
    if (stream_.ready()) stream_.close();
    if (!open_) list_ = {};
}

}  // namespace amr::vita
