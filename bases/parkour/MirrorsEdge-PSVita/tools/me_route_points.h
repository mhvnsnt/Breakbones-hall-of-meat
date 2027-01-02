// ME_ROUTE_POINTS=file: what a level offers to someone who writes a route. The places that the game counts as a way for
// the player, the triggers, the volumes that she climbs, swings or slides on, and the checkpoints. Once per set of levels.
// ME_ROUTE_HEIGHTS="file frame x0 y0 x1 y1 step ztop zbottom": the floor under a grid, as rows of 32-bit floats.
#pragma once
#include "core/particle_source.h"
#include "core/level_collision.h"
#include "core/world.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>
#include <string>

namespace amr::vita {
class RoutePoints {
    std::FILE* out = nullptr;
    std::set<std::string> seen;
public:
    RoutePoints() {
        if (const char* path = std::getenv("ME_ROUTE_POINTS")) out = std::fopen(path,"w");
        if (out) std::fprintf(out,"frame\tclass\tactor\tx\ty\tz\tyaw\tway\thalf_x\thalf_y\thalf_z\n");
    }
    ~RoutePoints() { if (out) std::fclose(out); }
    template<class Levels>
    void heights(const Levels& collision, int frame) {
        const char* text = std::getenv("ME_ROUTE_HEIGHTS");
        if (!text) return;
        std::istringstream in(text);
        std::string file;
        int at = 0;
        float x0, y0, x1, y1, step, top, bottom;
        if (!(in >> file >> at >> x0 >> y0 >> x1 >> y1 >> step >> top >> bottom) || at != frame) return;
        std::ofstream map(file,std::ios::binary);
        for (float y = y0; y < y1; y += step)
            for (float x = x0; x < x1; x += step) {
                const auto hit = collision.trace({x,y,top},{x,y,bottom});
                const float z = hit.hit ? hit.location.z : bottom;
                map.write(reinterpret_cast<const char*>(&z),sizeof z);
            }
    }
    void sample(World& w, int frame) {
        if (!out || frame % 60) return;
        for (auto* a : w.actors()) {
            if (!w.is_live(a)) continue;
            const bool nav = apt::is_a(a,"NavigationPoint");
            if (!nav && !apt::is_a(a,"Trigger") && !apt::is_a(a,"Volume")) continue;
            if (!seen.insert(a->path()).second) continue;
            const auto p = w.get_vec(a,"Location");
            const auto half = apt::property(apt::property(a,"BrushComponent").object(),"Bounds").field("BoxExtent");
            const auto size = [&](const char* axis) { return half.field(axis).as<float>(PropKind::Float); };
            std::fprintf(out,"%d\t%s\t%s\t%.0f\t%.0f\t%.0f\t%d\t%d\t%.0f\t%.0f\t%.0f\n",frame,a->cls->path().c_str(),a->path().c_str(),p.x,p.y,p.z,
                         w.get_rot(a,"Rotation").yaw,nav && w.get_bool(a,"bCanBePlayerNavigationPoint"),
                         size("X"),size("Y"),size("Z"));
        }
        std::fflush(out);
    }
};
}  // namespace amr::vita
