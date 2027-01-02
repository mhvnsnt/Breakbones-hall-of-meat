// What the options of the menus have changed in a running chapter, read where the game uses it.
#pragma once

#include <iosfwd>

#include "core/me_save.h"
#include "core/me_sp01.h"

namespace amr {
// One line "effect <name> <value>" for each of them. Moves the camera for a few frames.
void print_settings_effects(sp01::Session& session, const MeProfile& profile, std::ostream& out);
}  // namespace amr
