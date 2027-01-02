#pragma once

#include <string>
#include <vector>

#include "core/linker.h"
#include "core/vm.h"

namespace amr::ui {

// The scenes of a package are only the model of the copy that the client opens (copy_scene). Between two openings their
// widgets keep their names and their place in the package, but not their values: these are read again from the file.
// The scene object itself keeps its values, because the scripts ask a scene for its tag without opening it.
struct ShelfCount {
    size_t scenes = 0, objects = 0, bytes = 0;
};
// For the packages that stay as long as the linker. Twice does no harm.
ShelfCount shelve_scenes(Linker& linker);
extern bool menu_shelf;      // off: all stays in memory, as before the shelf. On: menu_shelf.flag, host ME_MENU_SHELF
extern bool scenes_checked;  // each scene is built again at once and compared with what left. Host: ME_SCENES_CHECK

// The last loan: its objects, and the time to read them. MeMenus writes it down.
struct LoanCount {
    size_t objects = 0;
    uint64_t us = 0;
    std::string scene;  // the last one that was copied
};
extern LoanCount last_loan;

// The values of these objects, for as long as the loan lasts.
class SceneLoan {
public:
    SceneLoan(Vm& vm, const std::vector<Object*>& objects);
    ~SceneLoan();
    SceneLoan(const SceneLoan&) = delete;
    SceneLoan& operator=(const SceneLoan&) = delete;

private:
    std::vector<Object*> built_;
};

// The skins, the fonts and the pictures of the menu packages, which nothing uses while no scene is open.
class SkinShelf {
public:
    // Gives their values back. The packages are the ones that `ours` names.
    void put_away(Linker& linker, bool (*ours)(const std::string& name));
    // Reads them again. Nothing to do when they are there.
    bool take_out(Linker& linker, std::string& why);
    bool away() const { return away_; }
    size_t objects() const { return objects_.size(); }

private:
    std::vector<Object*> objects_;  // they stay as long as the linker
    bool known_ = false, away_ = false;
};

}  // namespace amr::ui
