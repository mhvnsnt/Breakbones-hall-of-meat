#pragma once
// A surface whose material Kismet changes. The cook makes one draw for each material that the surface can wear, at the same
// place, and the name of the material of the draw says which: "<path>@<level>|<component>|<section>|<asked>". `asked` is the
// path that Kismet gives, "None" for no material, and empty for the material that the level starts with.

#include <string>

namespace amr::vita {

struct WornMaterial {
    std::string path;   // of the material of the draw
    std::string where;  // <level>|<component>|<section>
    std::string asked;

    std::string name() const { return path + '@' + where + '|' + asked; }
    bool parse(const std::string& name) {
        const auto bar = name.rfind('|');
        // The other look of a worn material ends with "@<slot>:<values>". It is not worn itself.
        if (bar == std::string::npos || name.find('@', bar) != std::string::npos) return false;
        const auto at = name.find('@');
        if (at == std::string::npos || at > bar) return false;
        path = name.substr(0, at);
        where = name.substr(at + 1, bar - at - 1);
        asked = name.substr(bar + 1);
        return true;
    }
    // The path of the material, without the surface that wears it.
    static std::string material(const std::string& name) {
        return name.find('|') == std::string::npos ? name : name.substr(0, name.find('@'));
    }
};

}  // namespace amr::vita
