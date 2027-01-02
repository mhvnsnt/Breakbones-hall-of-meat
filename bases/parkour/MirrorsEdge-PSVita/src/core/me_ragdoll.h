#pragma once

#include <string>
#include <vector>

#include "skelmesh.h"

namespace amr {
class World;
// The fall of before the walls: ME_RAGDOLL_OPEN on the host, ragdoll_open.flag on the console.
extern bool ragdoll_open;
extern size_t me_ragdoll_questions;  // box sweeps of the parts so far, for the tests and the cost

// Full physics handoff for a fallen TdBotPawn. This owns a copy of the
// PhysicsAsset shapes and joint frames. It holds no pointers into streamed
// packages. The pawn's script still owns collision, lifetime and recycling.
class MeRagdoll {
public:
    bool start(World& world, Object* component, const SkelMesh& mesh,
               const std::vector<BoneXform>& local);
    void advance(World& world, Object* component, const SkelMesh& mesh, float dt,
                 std::vector<BoneXform>& local);
    // A push of a script on the body of one bone. The point is a place in the world, zero is the middle of the body.
    void add_impulse(const SkelMesh& mesh, const std::string& bone, Vec3 point, Vec3 impulse, bool velocity_change);
    // AddRadialImpulse on a figure that fell, 0x00d48ab0: each part takes its own share. The arguments are those of a loose body.
    void blast(Vec3 origin, float radius, float strength, bool fades, bool speed);
    // The fields of this tick on each part, 0x00d4b930. `channel` is that of the component. True when something was pushed.
    bool drive(const std::vector<struct MeForceField>& fields, uint8_t channel, bool ignores_round);
    // SetRBLinearVelocity, 0x00d46af0: every part takes the speed. World units.
    void set_velocity(Vec3 velocity, bool add);
    void sleep();
    void wake();
    size_t body_count() const { return bodies_.size(); }
    size_t joint_count() const { return joints_.size(); }
    Vec3 body_velocity(size_t body) const { return bodies_[body].velocity; }
    Vec3 body_spin(size_t body) const { return bodies_[body].angular; }
    float body_mass(size_t body) const;
    bool asleep() const { return asleep_; }
    // The parts that a floor or a wall held in the last tick, one for each step. `speed` is that of the point just before.
    // Empty unless the component asked for it (bNotifyRigidBodyCollision).
    struct Touch { Vec3 at, normal, speed; };
    const std::vector<Touch>& touches() const { return touches_; }
    // The speed that the first bone with a body had before this tick.
    Vec3 kept_speed() const { return kept_; }
    // How far the worst joint is from its two anchors, and past its limits in degrees. For the tests.
    void joint_errors(float& gap, float& degrees) const;

private:
    friend class MeRigidBodies;  // exchange impulses at the actual shapes, in metres
    struct Shape {
        Vec3 center{}, x{}, y{}, z{};  // box half axes or capsule half segment Z
        float radius = 0;
    };
    struct Body {
        Quat rotation{}, previous_rotation{};
        Vec3 center{}, position{}, previous{}, velocity{}, angular{};
        Vec3 driven{};  // what the fields give, world units a second a second
        float inverse_mass = 0, inverse_inertia = 0;
        float friction = 0, restitution = 0, linear_damping = 0, angular_damping = 0;
        float sleep_energy = 0;
        std::vector<Shape> shapes;
        Vec3 probe{}, normal{}, floor{};
        // What stands beside the part, or the top of a rail under it: a plane of the world, none while `side` is zero.
        Vec3 side{}, side_at{};
        // A loose surface under the part, renewed by the scene for the next pose tick.
        struct Support { Vec3 normal{}, at{}, speed{}; bool touching = false; } prop;
        // The way that the last question knows: from a place where nothing was, to where the part was going, and how far
        // nothing is in it.
        Vec3 clear{}, asked{}, open{};
        float core = 0;         // half edge of the cube that every shape of the part holds
        bool sampled = false;
        bool loose = false;     // it passes what stands beside it, see kTorn
        bool met = false;       // the first question was asked
        bool touching = false, leaning = false, leant = false;  // this step, and the step before
        Vec3 floor_arm{}, side_arm{};                           // from the middle of the part to what touches
        bool read(Object* setup);
        void support(Object* pawn, Vec3 origin);
        void beside(Object* pawn, Vec3 origin, float dt);
        bool contact(Vec3 normal, Vec3 at, float patch, Vec3& arm);
        float reach(Vec3 way) const;
        void rotate(Vec3 vector);
    };
    struct Joint {
        int child, parent;
        Vec3 a{}, b{};
        Quat frame_a{}, frame_b{};
        Vec3 limits{};
        float torn = 0;  // seconds that its two parts are held apart
        Quat target(const Body& first, const Body& second) const;
        Vec3 gap(const Body& first, const Body& second) const;
        void project(Body& first, Body& second) const;
    };
    void step(Object* owner, float gravity, float dt);
    std::vector<Body> bodies_;
    std::vector<Joint> joints_;
    std::vector<int> by_bone_;
    std::vector<BoneXform> composed_;
    std::vector<Touch> touches_;
    Vec3 kept_{};
    bool heard_ = false;
    Vec3 origin_{};
    float pending_ = 0;
    float quiet_time_ = 0;
    float resting_time_ = 0;  // since something held the body
    bool active_ = false, initial_ = true, asleep_ = false;
};

}  // namespace amr
