#pragma once

#include <memory>
#include <unordered_map>
#include <vector>

#include "collision.h"
#include "object_set.h"
#include "skelmesh.h"

namespace amr {
class World;

// A/B control: a loose prop gets a body from a blow alone, a bounce is heard above 2 m/s. On until the bodies have been
// measured on the console: ME_LOOSE_NEW, or loose_new.flag there, gives every loose prop its body.
extern bool loose_old;
// Tests and comparisons on the host: every step casts all its rays again.
extern bool loose_rays_slow;

// What a body is and what it takes. Two meet when one of them takes the channel of the other: 0x00f8c6b0 gives a shape its channel
// and its mask, and the scene compares them crosswise (0x00ac525d). The still meshes and the volumes of a level take nobody.
struct MeBodyChannels {
    uint32_t takes = 0;  // one bit for each ERBCollisionChannel
    uint8_t is = 0;
    bool agree(const MeBodyChannels& other) const { return (other.is < 32 && (takes >> other.is & 1)) || (is < 32 && (other.takes >> is & 1)); }
};

// Actors that the physics library of the PC moves (PHYS_RigidBody), one body each: a thrown grenade, a dropped weapon,
// a dead rat that a blast throws, a loose door that she barges.
// The scene steps once a frame, after the actors. It walks the bodies that are awake: one that sleeps costs nothing.
class MeRigidBodies {
public:
    // One body of an actor. Lengths are in metres, as in the library: the last bits of a place depend on it.
    struct Body {
        struct Shape {
            Vec3 center{}, x{}, y{}, z{};  // half axes of a box, half segment (z) of a capsule, nothing for a ball
            float radius = 0;
        };
        std::vector<Shape> shapes;  // about the centre of mass, in the axes of the bone
        Quat rotation{0, 0, 0, 1};  // of the bone
        Vec3 position{};            // of the centre of mass
        Vec3 velocity{}, angular{};
        Vec3 pushed{}, twisted{};   // the part of both that an impulse gave since the last step: nothing bounces with it
        Vec3 driven{}, turned{};    // what the fields of this tick give: metres, and radians, a second a second
        Vec3 center{};              // centre of mass seen from the bone
        float inertia[9]{};         // inverse, for a mass of one
        float mass = 1;             // only an impulse asks for it: one body on a still world
        float reach = 0;            // from the centre of mass to the farthest point
        float friction = .7f, restitution = .3f, linear_damping = .01f, angular_damping = 0;
        float sleep_energy = .5f, quiet = 0;
        bool asleep = false, struck = false;
        uint64_t made = 0;   // which body this is, in the order in which they were made. An address can come back
        uint64_t still = 0;  // since it lies still and its mesh shows it: a number that no other rest has. 0 while it moves

        // Without a physics asset (`setup` null) the body is the box of the drawn mesh.
        bool read(Object* setup, float scale, Vec3 drawn_middle, Vec3 drawn_half, Vec3 stretch = {1, 1, 1});
        // A surface that the body may meet: a point on it and its normal, towards the body.
        struct Plane {
            Vec3 at{}, normal{};
            const Vec3* arm = nullptr;  // the one point of the body that touches, seen from the centre of mass; all corners without
            float skin = 0;             // a shape of the world has one too: the touch starts that much earlier
            Object *actor = nullptr, *component = nullptr;  // whose surface it is
            float pushed = 0;           // the impulse of the last step along the normal, for a mass of one
            Vec3 speed{};               // of the surface, metres a second
        };
        // One step under way. Bodies that touch each other take its three parts together.
        struct Work {
            struct Contact { Vec3 arm, normal; float target, pushed; Vec3 rubbed, speed; Plane* plane; };
            static constexpr int kContacts = 64;
            Contact contacts[kContacts];
            int count = 0;
            Vec3 correction{};
            Vec3 pushed{}, twisted{};  // those of the body, which the step has used up
            bool held = false;         // another body touches it
        };
        void begin(float gravity, float dt, std::vector<Plane>& planes, Work& work);
        void pass(Work& work);
        void end(float dt, Work& work);
        void rest();
        Vec3 speed_at(Vec3 arm) const;
        void step(float gravity, float dt, std::vector<Plane>& planes);
        Vec3 bone() const;
        // The change of the spin that a torque gives to a mass of one, both in the axes of the world.
        Vec3 turn(Vec3 torque) const;
        // The box around the shapes in the world, as the PC bounds a mesh with a physics asset (0x00d1fb60, 0x00bd7de0).
        void bounds(Vec3* middle, Vec3* half) const;
        // An impulse in world units, at a place in world units.
        void push(Vec3 impulse, Vec3 at, bool speed);
    };

    // The body of a component, made at the pose the component has now. Null for an actor that does not move this way.
    // `whole` is the actor of a loose prop. A skeletal one is taken as one stiff box: its joints are not simulated.
    // A new body sleeps when its actor has no speed (0x00bd9c20).
    Body* of(World& world, Object* component, Object* whole = nullptr);
    Body* find(Object* component);
    // The component of the body that an actor has now, or null.
    Object* part(const Object* actor) const;
    // Every change of the speed of a body wakes it.
    void wake(Object* component);
    void sleep(World& world, Object* component);
    // Drops the new body of a prop that still sleeps where the level put it.
    bool leave(Object* component);
    // AddRadialImpulse on one component, 0x00d44fb0. `speed`: a change of speed, else the mass divides it.
    void blast(World& world, Object* component, Object* whole, Vec3 origin, float radius, float strength, bool fades, bool speed);
    void remove(const Object* actor);
    void remove(const ObjectSet& unloaded);
    bool first_sound = true;  // which of the two sounds of a hit comes next, for all props
    void place(World& world, Object* component, const Vec3* at, const Rot3* rotation);
    // The fields push the bodies that stand in them, and wake them (0x00d45fa0, 0x00d45220). A prop of the
    // level that a field reaches gets its body here.
    void drive(World& world, const std::vector<struct MeForceField>& fields);
    // An actor that a track moved pushes what is loose, 0x00d46230. The pose is the one before the move.
    void moved(Object* actor, Vec3 at, const Rot3& rotation);
    void step(World& world, float dt);
    bool drives(World& world, const Object* actor);
    // Whether something here moves this actor of physics 10.
    bool moves(World& world, const Object* actor);
    size_t size() const { return bodies_.size(); }
    // The dropped weapons: the actor, its component, its body. In no order: sort by `made`.
    template <class Fn> void pickups(Fn&& fn) const {
        for (const auto& [component, entry] : bodies_)
            if (entry.before_scene) fn(entry.actor, component, entry.body);
    }
    size_t awake() const { return awake_.size(); }
    // Of the last tick: rays against the level, and tests of two shapes of bodies.
    size_t rays() const { return rays_; }
    size_t pair_tests() const { return pair_tests_; }
    // Where one line about the bodies goes: after 60 ticks with one awake, and when the last one sleeps. The console sets it.
    static void (*log)(const char* line);

private:
    struct Entry {
        Object* actor = nullptr;
        Body body;
        Quat drawn{};  // from the axes of the drawn mesh to those of the bone
        bool before_scene = false;  // a pickup ticks before the scene, so its place is one frame behind
        bool moving = true;
        bool prop = false;  // a KActor: the actor turns with its body, and each corner meets what is around it
        bool listed = false;
        bool fixed = false;   // a mover: nothing pushes it, it only goes where its track puts it
        bool exact = true;    // its shapes are those of the mesh, not boxes round them
        const Object* mesh = nullptr;  // of a mover: a script can dress it anew
        uint32_t stepped = 0;  // the tick that moved it last
        // What the rays found, kept while no corner moved farther than they looked ahead.
        struct Wall { Vec3 at{}, normal{}; size_t arm = 0; float skin = 0; Object *actor = nullptr, *component = nullptr; };
        std::vector<Wall> walls;
        std::vector<Vec3> bars;  // points of its long faces that lie on a narrow thing, from its middle and in its axes
        Vec3 looked_from{};
        Quat looked_turn{};
        float ahead = 0;  // how much farther than usual it looked, for the way of one tick
        int looks = 0;  // how many more steps may use them
        // The speeds of the last two scenes, in world units, as the actor read them (0x00ea3980). A contact asks the older one.
        Vec3 last{}, before{};
    };
    // Two that touched in one step of the scene.
    struct Touch {
        Object *actor = nullptr, *component = nullptr;  // the other one
        Vec3 at{}, normal{}, arm{};
        Vec3 other_arm{};  // when the other one is a body too
    };
    // The bodies that can meet in this tick, stepped together. Most often one alone.
    struct Member {
        Object* component = nullptr;
        Entry* entry = nullptr;
        float gravity = 0;
        bool collides = false, struck = false;
        MeBodyChannels channels;
        CollisionActorFilter filter;
        uint64_t batch = 0;  // of the rays that look around it in one step
        std::vector<Vec3> arms;
        struct Round { Vec3 center{}; float radius = 0; };
        std::vector<Round> rounds;  // the ball that an arm belongs to, for the arms after those of the boxes
        std::vector<Body::Plane> planes;
        std::vector<Touch> touches;
        Body::Work work;
    };
    // Where two of them touch. The impulses are those of the true masses.
    struct Pair {
        Member *one = nullptr, *other = nullptr;
        Vec3 at{}, arm{}, other_arm{}, normal{};  // the normal points to `one`
        float target = 0, pushed = 0, friction = 0;
        Vec3 rubbed{};
    };
    void write(World& world, Object* component, Entry& entry);
    void list(Object* component, Entry& entry);
    Body* keep(Object* component, Entry&& entry);
    void report(World& world, Object* component, const Touch& touch, const struct MeContactInfo* info = nullptr);
    void touch(Member& member, float h);
    void find_bars(Member& member, size_t first);
    void look(Member& member, float h);
    void look_ahead(Member& member, float h);
    struct FigureContact;
    void meet_figures(World& world, float dt, std::vector<FigureContact>& contacts);
    void near_props(World& world, float dt);
    void wake_by_movers(World& world);
    Entry* mover(World& world, Object* actor);
    void near_movers(World& world, float dt);
    void know_actors(World& world);
    std::vector<Object*> props_, movers_;
    int known_ = 0;  // ticks until the two lists are made again
    void join(World& world, Object* component, Entry& entry);
    void gather(World& world, Object* component, Entry& entry, float dt);
    void meet(Member& one, Member& other, float h);
    static void pass(Pair& pair);
    void step_group(float h, std::vector<FigureContact>& contacts);
    std::unordered_map<Object*, Entry> bodies_;
    std::vector<Object*> awake_, order_;
    std::vector<std::unique_ptr<Member>> group_;  // the first `members_`; the rest are kept for later ticks
    size_t members_ = 0;
    // Kept from tick to tick for their memory.
    struct Told { Object* component = nullptr; bool struck = false; std::vector<Touch> touches; };
    std::vector<Told> told_;
    std::vector<std::pair<Vec3, float>> about_;
    struct Sleeper { Object *actor, *component; Vec3 at; };
    std::vector<Sleeper> sleepers_;
    std::vector<std::pair<uint64_t, Object*>> found_;
    std::vector<const Object*> apart_;  // the bodies and movers of the group, no walls for each other: its filters ask here
    std::unordered_map<Object*, Entry> fixed_;       // the movers that something loose came near, by actor
    std::vector<std::unique_ptr<Member>> walls_;     // those near a body that is awake: the first `near_`
    size_t near_ = 0;
    struct Moved {
        Object* actor = nullptr;
        Vec3 was{};
        Rot3 turn{}, end_turn{};  // before and after the move
        Vec3 now{};              // read at the start of the step
        mutable Quat back{};
        mutable bool turned = false;
        const Quat& back_turn() const;  // from the axes of now to those of before
        Vec3 middle{}, half{};   // the box round it, in metres
    };
    std::vector<Moved> moved_;   // in this tick
    float tick_seconds_ = 0;
    std::vector<Pair> pairs_;
    size_t rays_ = 0, pair_tests_ = 0;
    uint32_t tick_ = 0;
    struct Cost { uint32_t ticks = 0; uint64_t awake = 0, most_awake = 0, rays = 0, tests = 0, ns = 0, most_ns = 0; } cost_;
    void step_all(World& world, float dt);
    bool figures_driven_ = false;
    std::vector<std::pair<uint64_t, Object*>> woken_;  // by the fields of this tick, kept for its memory
    bool driven_ = false;  // a field pushed something in the last tick
};

// A contact, 0x00ea6840. The speed of one side is the one that its actor kept, or that of the point of contact when it kept none.
Vec3 me_contact_speed(Vec3 kept, Vec3 point);
// How fast the two close along the normal.
float me_closing_speed(Vec3 one, Vec3 other, Vec3 normal);
// Whether the script of the actor hears it: a component with a threshold of 0 never tells.
inline bool me_script_hears(float threshold, float closing) { return threshold > 0 && closing >= threshold; }
// A place where two bodies touch, for a script that asks how hard it was.
struct MeContactInfo { Vec3 at{}, normal{}, speeds[2]{}; };
// The two components of a contact, as the event of the script gets them, and the place when there is one.
void me_tell_components(const Function* event, uint8_t* parms, const Object* mine, const Object* other, const MeContactInfo* info = nullptr);
// What touched the parts of a figure that fell, told to its actor. The last thing to do with the figure: a script answers.
void me_tell_fallen(World& world, Object* actor, Object* component, const class MeRagdoll& figure);

// What a KActor makes of a contact, 0x00ea8a10: how hard it is (the speed along the normal, or the spin when that says more) and how
// fast it slides, both in world units a second. `apart` and `spin` are the difference of the two speeds and of the two spins.
struct MePropContact { float hard = 0, slides = 0; };
MePropContact me_prop_contact(Vec3 apart, Vec3 spin, Vec3 normal);
// The material that a loose prop hits with, 0x00ea0d10: of its component, else of its mesh. The PC then takes the
// default of the engine (EngineMaterials.DefaultPhysicalMaterial). No package of the game has it, so it could only be an empty one.
Object* me_prop_material(World& world, Object* prop);
// Its sound and its sparks. `at` and `normal` are those of the contact in the world, `one` when the prop is the first of the two.
void me_prop_heard(World& world, Object* prop, MePropContact contact, Vec3 at, Vec3 normal, bool one);
void me_prop_tick(World& world, Object* prop);

// What a blast gives to a body: AddRadialImpulse, 0x00d44fb0. The place of the centre of mass and the answer are in
// metres, `origin` and `radius` in world units. Nothing beyond the radius.
Vec3 me_radial_impulse(Vec3 origin, float radius, float strength, bool fades, Vec3 centre);

}  // namespace amr
