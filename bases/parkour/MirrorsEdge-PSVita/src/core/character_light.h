// The light of people and of the things that they carry, as UE3's DynamicLightEnvironmentComponent makes it: the lights of
// the loaded levels summed at one point, about three times a second, with a blend in between.
// docs/engine/rule-character-light.md
#pragma once

#include <array>
#include <cstdint>
#include <vector>
#include <memory>

#include "ue_math.h"
#include "vm.h"

namespace amr {
class World;
class CollisionWorld;

// Second order spherical harmonics of a light, one set per colour. `value(n)` is what a white wall that faces `n` gets:
// a lamp of strength I in direction d gives I/4 + I/2 (n.d) + ..., the smooth form of I max(0, n.d).
struct LightSphere {
    float c[3][9]{};

    void lamp(const Vec3& towards, const float color[3], float gain = 1);
    void sky(const float upper[3], const float lower[3]);
    // The light that the floor and the walls throw back: the opposite sides, `share` of it, with twice the colour.
    void bounce(float share);
    void glow(const float color[3]);  // the same from every side: AmbientGlow
    void add(const LightSphere& other);
    void towards(const LightSphere& other, float alpha);  // other when alpha is 1
    void value(const Vec3& n, float out[3]) const;
    // Taken apart as the PC does: one lamp in the main direction, and the rest.
    struct Lamp { Vec3 towards{0, 0, 1}; float color[3]{}; };
    Lamp main_lamp(LightSphere* rest) const;
};

// What the program of the characters shows: ambient + lamp * max(floor, n.direction).
// What a spot keeps of its two angles, in degrees (0x00f62690).
struct SpotCone {
    float inner = 1, outer = 0;  // cosines
    float scale = 1;             // of the step from the outer to the inner one
};
SpotCone spot_cone(float inner, float outer);

struct CharacterShade {
    float ambient[3]{1, 1, 1}, lamp[3]{};
    Vec3 direction{0, 0, 1};
    float floor = 0;  // -1: the lamp goes on around the body, in a straight line
    // The colour of the second light, for the surfaces that have one (MeSecondLight of core/material.h), and the way up.
    float second[3]{};
    Vec3 up{0, 0, 1};
};
// The lamp of the PC, and the rest of the light without its direction.
CharacterShade character_shade(const LightSphere& light);
CharacterShade character_shade(LightSphere light, float bounce, const float glow[3]);

// What is left of the light of the ground in the shadow of a body, and where the shadow comes from. 0x00ff3e50
struct ShadowShade {
    bool any = false;
    Vec3 towards{0, 0, 1};
    float left[3]{1, 1, 1};
};
ShadowShade shadow_shade(const LightSphere& cast);

// Shadows under people, people_shadows.flag on the console, ME_PEOPLE_SHADOWS on the host. Off: nothing is summed for them.
extern bool people_shadows;

class CharacterLights {
public:
    struct Light {
        enum class Kind : uint8_t { Point, Spot, Directional, Sky } kind = Kind::Point;
        bool dynamic = false;  // rides or was made in the game: read again in every tick
        bool changes = false;  // not bStatic: a scene may fade it or change its radius while it stands
        bool shadows = false;
        bool composite = false;  // bCastCompositeShadow: takes part in the one shadow of a body
        Object* actor = nullptr;
        Object* component = nullptr;
        uint32_t read = 0;  // the tick that read its place and radius
        uint32_t channels = 0, plain = 0;  // for a light environment, for a mesh without one
        Vec3 at{}, direction{};  // the way the light travels
        float radius = 0, falloff = 2;
        SpotCone cone;
        std::shared_ptr<const struct MeLightVolumes> volumes;
    };
    // The light environment of one actor.
    struct Settings {
        uint32_t channels = 0;
        bool environment = false;  // a mesh without one meets the lamps by their own channels
        float interval = .3f, hidden = 4.f, bounce = 0, glow[3]{};
        bool casts = false;
        // The lamp that makes a shadow where no other does, and the distances of the light and of the end, in radii.
        float ambient[3]{.15f, .15f, .15f};
        Vec3 ambient_from{0, 0, 1};
        float light_distance = 1.5f, shadow_distance = 1;
        Vec3 extent{};
        float radius = 0;  // of the bounds of the mesh, 0: not known
    };
    // One light of the last sum, for reports of the host.
    struct Part { const Light* light; Vec3 towards; float color[3], lower[3]; };

    void actor_listed(World& w, Object* actor);
    void actor_unlisted(const Object* actor);
    void remove(const ObjectSet& removed);
    void reset();

    // What sample() gives: the light before the bounce, which is a setting of each mesh of the actor, and before the glow.
    struct Lit {
        LightSphere direct, cast;  // cast: of the lamps that make the shadow
        float bounce = 0, glow[3]{}, light_distance = 0, shadow_distance = 0;
        bool casts = false;
        // The floor under the body, from the last ask_floor() that was answered.
        struct Floor { Vec3 at{}; double when = -1e9; bool found = false; float plane[4]{}; } floor;
    };
    // Once a tick, before sample(): a ray or two for the sums that are due. World::tick calls it at its end, where a ray
    // finds the list of the movers ready. Outside of the tick each ray reads every mover again, which costs more than the ray.
    void tick(World& w, double now);
    // The light at `at` of the actor `key` now. Once a tick for everybody in the picture. Somebody outside of it who is
    // asked for with visible = false has his light ready when he comes in; what he gets back means nothing.
    const Lit& sample(World& w, const Object* key, Object* mesh, const Vec3& at, double now, bool visible = true);
    // The light that sample() gave to `key` last, null when there is none: no data is not darkness.
    const Lit* known(const Object* key) const;
    // What is up to `down` below `from`? The next two ticks may ask it, for the last who wished it. It takes the place of
    // the ray to a lamp in both, and after it the sums have a tick for themselves.
    void ask_floor(const Object* key, const Vec3& from, float down) { floor_ = {key, from, down}; }
    static Settings settings(World& w, Object* mesh);
    static float bounce(World& w, Object* mesh);  // BouncedLightingIntensity alone

    // The sum at one point, with nothing kept.
    LightSphere sum(World& w, const Object* source, const Vec3& at, const Settings& settings, bool dynamic,
                    std::vector<Part>* parts = nullptr, LightSphere* cast = nullptr);

    const std::vector<Light>& lights() const { return lights_; }
    size_t riding() const { return riding_.size(); }
    // 0x00ff5b40: how much longer somebody far from the eye waits for his next sum.
    static float slower(float distance, float radius);
    // Where the player looks from. tick() asks the world; without a player nobody waits longer.
    void look_from(const Vec3& eye) { eye_ = eye, looks_ = true; }
    struct Counts { uint64_t sums = 0, rays = 0, near = 0, late = 0; } counts;

private:
    struct Answer { const Object* lamp; Vec3 at; double when; bool dark; };  // of a shadow ray
    struct State {
        const Object* key = nullptr;
        Settings settings;
        Vec3 from{};
        Lit shown;
        LightSphere current, next, built;  // built: the sum that is being made, up to `light`
        LightSphere cast, next_cast, built_cast;  // the same of the lamps that make the shadow
        size_t light = 0;
        double last = 0, before = 0;  // of the last sum, and of the last sample()
        float wait[2]{}, slower = 1;  // in the picture and out of it, near the eye
        double due() const { return last + double(wait[visible ? 0 : 1])*slower; }
        uint32_t draws = 0;
        bool building = false, ready = false, visible = false;
        std::vector<Answer> answers;
    };
    struct Fields;  // of one class of light components
    const Fields& fields(const Class* cls);
    void place(World& w, Light& light);
    void reach(Light& light);
    void scan(World& w);
    void again();
    void start(World& w, State& state, Object* mesh, const Vec3& at);
    void finish(State& state, double now);
    // From `light` on. False when the rays are used up: go on in the next tick.
    bool gather(World& w, const Object* source, const Vec3& at, const Settings& settings, bool dynamic, LightSphere& out,
                LightSphere* cast, size_t& light, int* rays, State* state, std::vector<Part>* parts);
    std::vector<State*> due_;
    int riding_rays_ = 0;
    struct FloorRay { const Object* key = nullptr; Vec3 from{}; float down = 0; Vec3 normal{}; float time = 1; bool found = false; };
    FloorRay floor_, floor_half_;  // wished, and asked of the level alone
    bool floor_last_ = false;
    uint32_t ticks_ = 0;
    double now_ = 0;
    Vec3 eye_{};
    bool looks_ = false;
    bool ready_ = false;
    std::vector<Light> lights_;
    std::vector<uint32_t> standing_, riding_;  // places in lights_: most of the hundreds stand, and only the others are asked in every tick
    // Place and squared radius of the lamps of standing_, in the same order. A lamp that may change is always in reach here.
    struct Reach { std::vector<float> x, y, z, square; } reach_;
    size_t next_in_reach(const Vec3& at, size_t from) const;
    void stand(uint32_t light);
    std::vector<State> states_;
    std::vector<Fields> fields_;

public:
    CharacterLights();
    ~CharacterLights();
};

}  // namespace amr
