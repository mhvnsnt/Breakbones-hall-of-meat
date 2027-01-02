// Application identity and window icon.
//
// The app id must match the installed desktop entry (skateit-recomp.desktop)
// so Wayland/X11 taskbars associate the window with the app menu icon.
#include <SDL3/SDL.h>

#include <cstddef>
#include <initializer_list>

#include "log.h"

extern const unsigned char g_app_icon_png[];
extern const size_t g_app_icon_png_size;

namespace app_icon {

void set_metadata() {
    SDL_SetAppMetadata("Skate It Recomp", "1.0", "skateit-recomp");
    SDL_SetHint(SDL_HINT_APP_ID, "skateit-recomp");
}

void apply(SDL_Window* window) {
    SDL_IOStream* io = SDL_IOFromConstMem(g_app_icon_png, g_app_icon_png_size);
    SDL_Surface* icon = io ? SDL_LoadPNG_IO(io, true) : nullptr;
    if (!icon) {
        LOG_WARN("window icon: %s", SDL_GetError());
        return;
    }
    // Smaller variants keep the icon crisp at taskbar/title-bar sizes.
    for (int size : {256, 128, 64, 48, 32, 16}) {
        if (SDL_Surface* s = SDL_ScaleSurface(icon, size, size, SDL_SCALEMODE_LINEAR)) {
            SDL_AddSurfaceAlternateImage(icon, s);
            SDL_DestroySurface(s);
        }
    }
    if (!SDL_SetWindowIcon(window, icon)) LOG_WARN("window icon: %s", SDL_GetError());
    SDL_DestroySurface(icon);
}

}  // namespace app_icon
