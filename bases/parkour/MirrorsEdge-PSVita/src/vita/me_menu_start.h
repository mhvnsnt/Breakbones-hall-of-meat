#pragma once

#include "core/me_menus.h"

namespace amr::vita {

// settings.sav can exist before the first checkpoint or survive a lost profile.sav.
// The scripts write both port settings back on every save, even a volume change.
inline void read_menu_settings(MeProfile& profile, const std::string& dir) {
    std::vector<uint8_t> content;
    std::string error;
    const auto file = load_me_settings(dir, content, error);
    profile.chosen_language = file == MeSettingsFile::Good ? settings_language(content) : std::string();
    profile.check_updates = file != MeSettingsFile::Bad && settings_updates(content);
}

// Hold both shoulders at startup to reach the port's language, display and
// updater options for this session. Leave the file on the card unchanged.
inline bool use_real_title(bool opted_in, uint32_t buttons) {
    constexpr uint32_t shoulders = MeMenuPad::L | MeMenuPad::R;
    return opted_in && (buttons & shoulders) != shoulders;
}

}  // namespace amr::vita
