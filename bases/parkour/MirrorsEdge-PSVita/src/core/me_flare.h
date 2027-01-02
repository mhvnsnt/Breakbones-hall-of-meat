// The flares of the lens that a level shows now: its LensFlareSource actors. What they look like is in ui/flares.fx, see
// vita/flare_picture.h.
#pragma once
#include <string>
#include <vector>

#include "core/vm.h"

namespace amr {
class World;

// lens_flares.flag: collect and draw them. Off: nothing of this runs.
extern bool lens_flares;

struct MeFlare {
    std::string look;        // name of the LensFlare object
    const void* owner = nullptr;  // tells one flare from another between two frames, never read
    Vec3 at, facing, up;          // facing: the way of its cone
    float color[4]{1, 1, 1, 1};
    float outer_cone = 0, inner_cone = 0, cone_fudge = 0, radius = 0;
};

void me_attach_flare(World& w, Object* component);
void me_flares(World& w, std::vector<MeFlare>& out);
}  // namespace amr
