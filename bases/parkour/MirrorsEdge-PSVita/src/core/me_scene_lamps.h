#pragma once
// The lamps that a scene switches, moves or fades. The PC never bakes one of them (PointLightMovable, SpotLightMovable), so
// each surface in reach asks them while the game runs.
#include <cstdint>
#include <vector>
#include <memory>

#include "me_light.h"
#include "vm.h"

namespace amr {
class World;

namespace vita { extern bool rooftop_light; }

// FConvexVolume arrays follow the tagged properties. The reflected fields are opaque pointers.
struct MeLightVolumes {
    using Hull = std::vector<std::array<float, 4>>;
    std::vector<Hull> include, exclude;
    static void keep(Object* component);
    static std::shared_ptr<const MeLightVolumes> read(Object* component);
    bool reaches(Vec3 at, Vec3 extent) const;
};

class MeSceneLamps {
public:
    void level_added() { dirty_ = true; }
    void remove(const ObjectSet& removed);
    // Once for each picture, after the last tick: the lamps that give light now, with their place, colour and reach.
    void update(World& w);

    // Values, never VM pointers. In the order of the actors, so a lamp keeps its rank while the same ones are on.
    const std::vector<me::PlacedLight>& live() const { return live_; }
    // The lighting channels of a wall: BSP and Static. 0 while no lamp is placed.
    uint32_t surface() const { return surface_; }
    size_t placed() const { return lamps_.size(); }

private:
    struct Lamp { Object* actor; uint32_t channels, composite; };
    std::vector<Lamp> lamps_;
    std::vector<me::PlacedLight> live_;
    uint32_t surface_ = 0;
    bool dirty_ = true;
};

}  // namespace amr
