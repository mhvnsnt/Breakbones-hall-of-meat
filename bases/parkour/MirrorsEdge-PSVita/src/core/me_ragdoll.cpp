#include "me_ragdoll.h"
#include "detmath.h"
#include "me_force_field.h"
#include "me_rigid_body.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>

#include "animtree.h"
#include "me_trace.h"
#include "natives_engine.h"
#include "particle_source.h"
#include "world.h"

namespace amr {
size_t me_ragdoll_questions = 0;
bool ragdoll_open = std::getenv("ME_RAGDOLL_OPEN") != nullptr;
namespace {

// UE3 world units per physics metre, SDK skin width and the default
// wake counter (PC 0x00abfcc7, 0x00bda1b8). Keep world positions relative
// to the mesh at handoff for sub-centimetre precision on the large roofs.
constexpr float kUnits = 50.f;
constexpr float kLookAhead = .1f;  // seconds
constexpr float kTorn = 8.f, kTornSeconds = .2f;  // a joint held apart, see MeRagdoll::advance
constexpr float kSkinWidth = .025f * kUnits;
constexpr float kWakeSeconds = .4f;
constexpr int kPasses = 8;
// The masses here come from volumes in world units. The PC measures them in physics metres before it raises them to .75:
// 1 / (50^3)^.75. Only an impulse needs the difference.
constexpr float kMass = 1.f / 6647.8705f;

Vec3 add(Vec3 a, Vec3 b) { return {a.x+b.x, a.y+b.y, a.z+b.z}; }
Vec3 sub(Vec3 a, Vec3 b) { return {a.x-b.x, a.y-b.y, a.z-b.z}; }
Vec3 mul(Vec3 a, float s) { return {a.x*s, a.y*s, a.z*s}; }
float dot(Vec3 a, Vec3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
float square(Vec3 a) { return dot(a, a); }
Vec3 unit(Vec3 a) { return mul(a, 1.f / std::sqrt(std::max(square(a), 1.e-12f))); }
Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y*b.z - a.z*b.y, a.z*b.x - a.x*b.z, a.x*b.y - a.y*b.x};
}
Quat inverse(Quat q) { return {-q.x, -q.y, -q.z, q.w}; }
Vec3 angle_delta(Quat q) { return mul({q.x, q.y, q.z}, q.w < 0.f ? -2.f : 2.f); }

bool mesh_frame(World& w, Object* component, const SkelMesh& mesh, BoneXform& frame) {
    const auto* r = mesh.rot_origin;
    Mat4 m;
    if (!animtree_mesh_matrix(w, component, mesh.mesh_origin, {r[0],r[1],r[2]}, m)) return false;
    const Vec3 x{m.m[0],m.m[1],m.m[2]}, y{m.m[4],m.m[5],m.m[6]}, z{m.m[8],m.m[9],m.m[10]};
    // The prologue's physics bodies are authored at unit pawn scale.
    if (std::abs(square(x)-1) > .001f || std::abs(square(y)-1) > .001f || std::abs(square(z)-1) > .001f)
        return false;
    frame = {quat_from_axes(x,y), {m.m[12],m.m[13],m.m[14]}};
    return true;
}

bool same_name(const std::string& a, const std::string& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) {
        return std::tolower(x) == std::tolower(y);
    });
}

float half_tangent(float degrees) {
    return detmath::tan(std::clamp(degrees, 0.f, 179.99f) * .00872664626f);
}

}  // namespace

bool MeRagdoll::Body::read(Object* setup) {
    auto* material = apt::property(setup, "PhysMaterial").object();
    auto value = [&](const char* name, float fallback) {
        return apt::property(material, name).as<float>(PropKind::Float, fallback);
    };
    friction = value("Friction", .7f);
    restitution = value("Restitution", .3f);
    linear_damping = value("LinearDamping", .01f);
    angular_damping = value("AngularDamping", 0.f);
    const bool sensitive = apt::property(setup, "SleepFamily").as<uint8_t>(PropKind::Byte) == 1;
    sleep_energy = (sensitive ? .01f : .5f) * kUnits * kUnits;
    auto geom = apt::property(setup, "AggGeom");
    float volume = 0, inertia = 0;
    for (bool box : {true, false}) {
        auto elements = geom.field(box ? "BoxElems" : "SphylElems");
        for (int i = 0; i < elements.array().num; ++i) {
            auto el = elements.element(i);
            if (el.field("bNoRBCollision").flag()) continue;
            auto matrix = el.field("TM");
            auto axis = [&](const char* key) { return matrix.field(key).as<Vec3>(PropKind::Struct); };
            auto size = [&](const char* key) { return el.field(key).as<float>(PropKind::Float); };
            Shape s;
            s.center = axis("WPlane");
            float v, moment;
            if (box) {
                s.x = mul(axis("XPlane"), .5f * size("X"));
                s.y = mul(axis("YPlane"), .5f * size("Y"));
                s.z = mul(axis("ZPlane"), .5f * size("Z"));
                v = size("X") * size("Y") * size("Z");
                moment = (square(s.x) + square(s.y) + square(s.z)) * (2.f / 9.f);
            } else {
                s.radius = size("Radius");
                s.z = mul(axis("ZPlane"), .5f * size("Length"));
                const float length = size("Length"), r = s.radius;
                const float caps = 4.f * r / 3.f;
                v = 3.14159265f * r * r * (length + caps);
                if (!(v > 0)) return false;
                const float tube = r*r / 3.f + length*length / 18.f;
                const float ends = .4f*r*r + length*length / 6.f + length*r / 4.f;
                moment = (length * tube + caps * ends) / (length + caps);
            }
            if (!(v > 0)) return false;
            center = add(center, mul(s.center, v));
            volume += v;
            inertia += v * moment;
            inertia += (2.f / 3.f) * v * square(s.center);
            shapes.push_back(s);
        }
    }
    if (shapes.empty()) return false;
    core = INFINITY;
    for (const auto& s : shapes)
        core = std::min(core, s.radius > 0 ? s.radius : std::sqrt(std::min({square(s.x), square(s.y), square(s.z)})));
    core /= std::sqrt(3.f);
    center = mul(center, 1.f / volume);
    for (auto& shape : shapes) shape.center = sub(shape.center, center);
    const float scale = apt::property(setup, "MassScale").as<float>(PropKind::Float, 1.f);
    // PC 0x00bda90c: mass scales *after* raising the shape mass to
    // .75, with a cap that matters for every body of the SWAT rig.
    // Common unit conversions cancel. Use the mean moment of inertia
    // about the combined centre to keep joint projection scalar on ARM.
    const float mass = volume * std::max(.0001f, value("Density", 1.f));
    inverse_mass = 1.f / (std::clamp(scale, .01f, 100.f) * detmath::pow(mass, .75f));
    inverse_inertia = inverse_mass / std::max(1.f, inertia / volume - (2.f / 3.f) * square(center));
    return true;
}

bool MeRagdoll::start(World& w, Object* component, const SkelMesh& mesh,
                       const std::vector<BoneXform>& local) {
    *this = {};
    if (!component || !component->outer || mesh.bones.size() != local.size()) return false;
    auto* asset = w.get_object(component, "PhysicsAsset");
    if (!asset) return false;
    const auto setups = apt::property(asset, "BodySetup");
    const auto joints = apt::property(asset, "ConstraintSetup");
    const int count = setups.array().num;
    BoneXform frame;
    if (count < 2 || size_t(count) > local.size() || joints.array().num != count - 1 ||
        !mesh_frame(w, component, mesh, frame)) return false;

    origin_ = frame.pos;
    const Vec3 velocity = w.get_vec(component->outer, "Velocity");
    by_bone_.assign(local.size(), -1);
    composed_.resize(local.size());
    for (size_t i = 0; i < local.size(); ++i) {
        const int parent = mesh.bones[i].parent;
        composed_[i] = parent >= 0 && size_t(parent) < i
            ? xform_mul(composed_[parent], local[i]) : local[i];
    }
    std::vector<Name> ids;
    bodies_.reserve(count);
    for (int i = 0; i < count; ++i) {
        auto* setup = setups.element(i).object();
        if (!setup) return false;
        const Name name = w.get_name(setup, "BoneName");
        const auto key = names().str(name);
        size_t bone = 0;
        while (bone < mesh.bones.size() && mesh.bones[bone].name != key) ++bone;
        if (bone == mesh.bones.size() || by_bone_[bone] >= 0) return false;
        by_bone_[bone] = i;
        ids.push_back(name);
        auto& body = bodies_.emplace_back();
        if (!body.read(setup)) return false;
        body.rotation = quat_normalize(quat_mul(frame.rot, composed_[bone].rot));
        body.position = quat_rotate(frame.rot, xform_point(composed_[bone], body.center));
        // The pose of a clip can hold a hand behind a wall. The axis of the pawn is on the right side of it.
        const float half = w.get_float(w.get_object(component->outer, "CylinderComponent"), "CollisionHeight");
        body.clear = sub(w.get_vec(component->outer, "Location"), origin_);
        body.clear.z = std::clamp(body.position.z, body.clear.z - half, body.clear.z + half);
        // SetAllBodiesFixed(false) inherits the owning actor's velocity,
        // not the last displacement of a hand or the animated root.
        body.velocity = velocity;
    }
    auto index = [&](Name key) { return int(std::find(ids.begin(), ids.end(), key) - ids.begin()); };
    for (int i = 0; i < joints.array().num; ++i) {
        auto* setup = joints.element(i).object();
        if (!setup) return false;
        Joint j{};
        j.child = index(w.get_name(setup, "ConstraintBone1"));
        j.parent = index(w.get_name(setup, "ConstraintBone2"));
        if (j.child == j.parent || j.child == count || j.parent == count) return false;
        // Pos1/Pos2 are in physics units. AggGeom dimensions and skeleton
        // translations are in world units. The PC conversion is 0.02.
        j.a = sub(mul(w.get_vec(setup, "Pos1"), kUnits), bodies_[j.child].center);
        j.b = sub(mul(w.get_vec(setup, "Pos2"), kUnits), bodies_[j.parent].center);
        j.frame_a = quat_from_axes(w.get_vec(setup, "PriAxis1"), w.get_vec(setup, "SecAxis1"));
        j.frame_b = quat_from_axes(w.get_vec(setup, "PriAxis2"), w.get_vec(setup, "SecAxis2"));
        const bool swing = w.get_bool(setup, "bSwingLimited");
        const bool twist = w.get_bool(setup, "bTwistLimited");
        j.limits = {half_tangent(twist ? w.get_float(setup, "TwistLimitAngle") : 180.f),
                    half_tangent(swing ? w.get_float(setup, "Swing1LimitAngle") : 180.f),
                    half_tangent(swing ? w.get_float(setup, "Swing2LimitAngle") : 180.f)};
        joints_.push_back(j);
    }
    active_ = true;
    return true;
}

float MeRagdoll::body_mass(size_t body) const { return kMass / bodies_[body].inverse_mass; }

// UPrimitiveComponent::AddImpulse (PC 00D459E0) with the body of 00D46450. Impulse and lever lose the same factor .02 on
// the way to the physics, so world units stay in the formula.
void MeRagdoll::add_impulse(const SkelMesh& mesh, const std::string& bone, Vec3 point, Vec3 impulse,
                            bool velocity_change) {
    if (!active_) return;
    int index = -1;
    for (size_t i = 0; i < by_bone_.size() && index < 0; ++i)
        if (by_bone_[i] >= 0 && (bone.empty() || same_name(mesh.bones[i].name, bone))) index = by_bone_[i];
    if (index < 0) return;
    auto& body = bodies_[index];
    body.velocity = add(body.velocity, velocity_change ? impulse : mul(impulse, body.inverse_mass / kMass));
    if (!velocity_change && square(point) > 0) {
        const Vec3 lever = sub(sub(point, origin_), body.position);
        body.angular = add(body.angular, mul(cross(lever, impulse), body.inverse_inertia / kMass));
    }
    asleep_ = false;
    quiet_time_ = resting_time_ = 0;
}

void MeRagdoll::wake() {
    asleep_ = false;
    quiet_time_ = resting_time_ = 0;
}

void MeRagdoll::sleep() {
    if (!active_) return;
    for (auto& body : bodies_) body.velocity = body.angular = {};
    asleep_ = true;
}

void MeRagdoll::blast(Vec3 origin, float radius, float strength, bool fades, bool speed) {
    if (!active_) return;
    for (auto& body : bodies_) {
        const Vec3 push = me_radial_impulse(origin, radius, strength, fades, mul(add(origin_, body.position), .02f));
        if (push.x == 0 && push.y == 0 && push.z == 0) continue;
        body.velocity = add(body.velocity, mul(push, speed ? 50.f : 50.f * body.inverse_mass / kMass));
        wake();
    }
}

bool MeRagdoll::drive(const std::vector<MeForceField>& fields, uint8_t channel, bool ignores_round) {
    bool pushed = false;
    for (auto& body : bodies_) {
        body.driven = {};
        for (const auto& field : fields) {
            Vec3 force;
            if (!field.bodies || channel == 1 || channel > 12 || !(field.channels >> channel & 1) || (field.round && ignores_round) ||
                !field.push(add(origin_, body.position), mul(body.velocity, .02f), &force)) continue;
            body.driven = add(body.driven, mul(force, 50.f * body.inverse_mass / kMass));
            pushed = true;
        }
    }
    if (pushed) wake();
    return pushed;
}

void MeRagdoll::set_velocity(Vec3 velocity, bool more) {
    if (!active_) return;
    for (auto& body : bodies_) body.velocity = more ? add(body.velocity, velocity) : velocity;
    wake();
}

// Probe the streamed level per rigid body, including both sides of a
// step. Keep the last tangent plane while resting on the same patch.
void MeRagdoll::Body::support(Object* pawn, Vec3 origin) {
    Vec3 d = sub(position, probe);
    if (sampled && d.x*d.x + d.y*d.y < 64.f && std::abs(d.z) < 48.f) return;
    sampled = true;
    probe = position;
    Vec3 start = add(origin, position), end = start;
    start.z += 24.f;
    end.z -= 96.f;
    SweepHit hit{};
    // Forced complex bypasses BodySetup, including streets made of boxes.
    // Use the ordinary world groups so triangle floors also remain eligible.
    if (me_trace::world_ray(pawn, start, end, 0x86, hit) && std::abs(hit.normal.z) > .1f) {
        floor = sub(hit.location, origin);
        normal = hit.normal.z < 0.f ? mul(hit.normal, -1) : hit.normal;
    } else {
        normal = {};
    }
}

void MeRagdoll::Body::rotate(Vec3 d) {
    rotation = quat_normalize(quat_mul({.5f*d.x, .5f*d.y, .5f*d.z, 1.f}, rotation));
}

// How far the shapes go from the middle of the part in a direction of the world.
float MeRagdoll::Body::reach(Vec3 way) const {
    const Vec3 n = quat_rotate(inverse(rotation), way);
    float far = 0;
    for (const auto& s : shapes)
        far = std::max(far, dot(s.center, n) + std::abs(dot(s.z, n)) + std::abs(dot(s.x, n)) + std::abs(dot(s.y, n)) + s.radius);
    return far;
}

static Vec3 nearest(Vec3 from, Vec3 to, Vec3 place) {
    const Vec3 line = sub(to, from);
    const float long_sq = square(line);
    return long_sq > 0 ? add(from, mul(line, std::clamp(dot(sub(place, from), line) / long_sq, 0.f, 1.f))) : from;
}

// The parts of the PC meet walls, parapets and rails with all their shapes (PhysX makes contacts at each step). Here a cube
// inside the part goes ahead on the way of the part, as far as the shapes reach beyond it. What it meets stays a plane until
// the part leaves that way by its own size. One question at most for each part and tick, none for one that lies still.
void MeRagdoll::Body::beside(Object* pawn, Vec3 origin, float dt) {
    const Vec3 next = add(position, mul(velocity, dt));
    if (met && square(sub(next, nearest(clear, asked, next))) < core * core) return;
    if (met) clear = nearest(clear, open, position);
    met = true;
    const bool held = square(side) > 0;
    asked = held ? next : add(position, mul(velocity, std::max(dt, kLookAhead)));
    Vec3 way = held ? mul(side, -1) : sub(asked, clear);
    if (!held) way.z = 0;
    Vec3 end = asked;
    if (square(way) > 0) {
        way = unit(way);
        end = add(end, mul(way, reach(way) + kSkinWidth));
    }
    const Vec3 line = sub(end, clear);
    const float length = std::sqrt(square(line));
    side = {};
    open = end;
    if (!length) return;
    ++me_ragdoll_questions;
    SweepHit hit{};
    if (!me_trace::world_box(pawn, add(origin, clear), add(origin, end), {core, core, core}, 0x86, hit)) return;
    if (hit.start_penetrating) {
        clear = open = position;
        return;
    }
    const float free = std::max(0.f, hit.time - kSkinWidth / length);
    open = add(clear, mul(line, free));
    if (free * free * length * length < square(sub(asked, clear))) asked = open;
    side = hit.normal;
    side_at = sub(sub(hit.location, origin), mul(side, core * (std::abs(side.x) + std::abs(side.y) + std::abs(side.z))));
    // The floor has its own ray.
    if (normal.z && dot(side, normal) > .99f && std::abs(dot(sub(side_at, floor), normal)) < kSkinWidth) side = {};
}

// `patch` is how far from the point `at` the plane is known, zero for a floor. A rail is no wall: an arm can lie across it.
bool MeRagdoll::Body::contact(Vec3 normal, Vec3 at, float patch, Vec3& arm) {
    if (!square(normal)) return false;
    const Vec3 n = quat_rotate(inverse(rotation), normal);
    const auto low = [&](Vec3 axis) {
        const float k = dot(axis, n);
        return std::abs(k) < .02f ? Vec3{} : (k > 0 ? mul(axis, -1) : axis);
    };
    float depth = 0;
    Vec3 lever{};
    for (const auto& shape : shapes) {
        Vec3 axis = low(shape.z);
        if (const float long_sq = square(axis); patch > 0 && shape.radius > 0 && long_sq > 0) {
            // From the place of the axis that is nearest to the line through the patch, towards its low end.
            const Vec3 to = sub(quat_rotate(inverse(rotation), sub(at, position)), shape.center);
            const Vec3 flat = sub(axis, mul(n, dot(axis, n))), off = sub(to, mul(n, dot(to, n)));
            const float flat_sq = square(flat);
            if (flat_sq > .01f) {
                const float near = std::clamp(dot(off, flat) / flat_sq, -1.f, 1.f);
                axis = mul(axis, std::min(1.f, near + patch / std::sqrt(flat_sq)));
            }
        }
        Vec3 p = add(shape.center, axis);
        if (shape.radius > 0) p = sub(p, mul(n, shape.radius));
        else p = add(p, add(low(shape.x), low(shape.y)));
        const float separation = dot(sub(position, at), normal) + dot(p, n);
        // Keep the contact skin around the shapes when projecting.
        if (kSkinWidth - separation > depth) {
            depth = kSkinWidth - separation;
            lever = p;
        }
    }
    if (!depth) return false;
    arm = quat_rotate(rotation, lever);
    Vec3 axis = cross(arm, normal);
    float amount = depth / (inverse_mass + inverse_inertia * square(axis));
    position = add(position, mul(normal, amount * inverse_mass));
    rotate(mul(axis, amount * inverse_inertia));
    return true;
}

// The nearest rotation of the first body that the limits allow.
Quat MeRagdoll::Joint::target(const Body& first, const Body& second) const {
    // Limit rotation in the two authored joint frames, not the mesh axes.
    // Split twist about the primary axis from the elliptical swing cone.
    Quat qa = quat_mul(first.rotation, frame_a), qb = quat_mul(second.rotation, frame_b);
    Quat q = quat_mul(inverse(qb), qa);
    if (q.w < 0) q = {-q.x,-q.y,-q.z,-q.w};
    const Quat twist = quat_normalize({q.x,0,0,q.w});
    const Quat swing = quat_mul(q, inverse(twist));
    float tx = twist.x / std::max(twist.w, .00001f);
    float sy = swing.y / std::max(swing.w, .00001f);
    float sz = swing.z / std::max(swing.w, .00001f);
    tx = std::clamp(tx, -limits.x, limits.x);
    if (limits.y <= 0) sy = 0;
    if (limits.z <= 0) sz = 0;
    const float y = limits.y > 0 ? sy / limits.y : 0;
    const float z = limits.z > 0 ? sz / limits.z : 0;
    const float ellipse = y*y + z*z;
    if (ellipse > 1.f) {
        const float scale = 1.f / std::sqrt(ellipse);
        sy *= scale;
        sz *= scale;
    }
    const Quat within = quat_normalize(quat_mul({0,sy,sz,1}, {tx,0,0,1}));
    return quat_mul(quat_mul(qb, within), inverse(qa));
}

void MeRagdoll::joint_errors(float& gap, float& degrees) const {
    gap = degrees = 0;
    for (const auto& j : joints_) {
        const auto &a = bodies_[j.child], &b = bodies_[j.parent];
        gap = std::max(gap, std::sqrt(square(j.gap(a, b))));
        degrees = std::max(degrees, std::sqrt(square(angle_delta(j.target(a, b)))) * 57.29578f);
    }
}

Vec3 MeRagdoll::Joint::gap(const Body& first, const Body& second) const {
    return sub(add(second.position, quat_rotate(second.rotation, b)), add(first.position, quat_rotate(first.rotation, a)));
}

void MeRagdoll::Joint::project(Body& first, Body& second) const {
    auto error = angle_delta(target(first, second));
    const float fraction = first.inverse_inertia / (first.inverse_inertia + second.inverse_inertia);
    first.rotate(mul(error, fraction));
    second.rotate(mul(error, fraction - 1.f));

    // The local anchor positions have to coincide even when one body
    // (e.g. the upper arm) has an unmodeled ancestor in the skeleton.
    const Vec3 ra = quat_rotate(first.rotation, a), rb = quat_rotate(second.rotation, b);
    const Vec3 gap = sub(add(second.position, rb), add(first.position, ra));
    const float length_sq = square(gap);
    if (length_sq < 1.e-7f) return;
    const Vec3 angular_a = cross(ra, gap), angular_b = cross(rb, gap);
    const float delta = 1.f / (first.inverse_mass + second.inverse_mass +
        (first.inverse_inertia * square(angular_a) + second.inverse_inertia * square(angular_b)) / length_sq);
    first.position = add(first.position, mul(gap, delta * first.inverse_mass));
    second.position = sub(second.position, mul(gap, delta * second.inverse_mass));
    first.rotate(mul(angular_a, delta * first.inverse_inertia));
    second.rotate(mul(angular_b, -delta * second.inverse_inertia));
}

void MeRagdoll::step(Object* pawn, float gravity, float dt) {
    for (auto& body : bodies_) {
        body.previous = body.position;
        body.previous_rotation = body.rotation;
        body.velocity.z += gravity * dt;
        if (body.driven.x != 0 || body.driven.y != 0 || body.driven.z != 0) body.velocity = add(body.velocity, mul(body.driven, dt));
        body.velocity = mul(body.velocity, std::max(0.f, 1.f - body.linear_damping * dt));
        body.angular = mul(body.angular, std::max(0.f, 1.f - body.angular_damping * dt));
        body.position = add(body.position, mul(body.velocity, dt));
        body.rotate(mul(body.angular, dt));
        body.leant = body.leaning;
        body.touching = body.leaning = false;
        body.support(pawn, origin_);
        if (!loose_old && body.prop.normal.z > 0) {
            body.prop.at = add(body.prop.at, mul(body.prop.speed, dt));
            body.prop.touching = false;
        }
    }
    for (int pass = 0; pass < kPasses; ++pass) {
        for (size_t i = 0; i < joints_.size(); ++i) {
            const Joint& j = joints_[pass & 1 ? i : joints_.size()-1-i];
            j.project(bodies_[j.child], bodies_[j.parent]);
        }
        for (auto& body : bodies_) {
            if (body.contact(body.side, body.side_at, 2.f * body.core, body.side_arm)) body.leaning = true;
            if (body.contact(body.normal, body.floor, 0, body.floor_arm)) body.touching = true;
            if (!loose_old && body.prop.normal.z > 0) {
                Vec3 arm;
                if (body.contact(body.prop.normal, body.prop.at, 2.f * body.core, arm)) body.prop.touching = true;
            }
        }
    }
    bool stable = true, supported = false;
    size_t resting = 0;
    // The planes of the parts change under a body that lies against two things, and could move it for ever. PhysX has its
    // own way to sleep, here the body turns heavy to move after two seconds on its support.
    const float calm = std::max(0.f, 1.f - 4.f * std::max(0.f, resting_time_ - 2.f) * dt);
    for (auto& body : bodies_) {
        const Vec3 before = body.velocity;
        if (heard_ && !initial_) {
            const auto hear = [&](Vec3 normal, Vec3 arm) { touches_.push_back({add(origin_, add(body.position, arm)), normal, add(before, cross(body.angular, arm))}); };
            if (body.leaning) hear(body.side, body.side_arm);
            if (body.touching) hear(body.normal, body.floor_arm);
        }
        // Correct initial overlaps without turning a joint or floor
        // correction at handoff into an artificial launch impulse.
        if (!initial_) {
            body.velocity = mul(sub(body.position, body.previous), 1.f / dt);
            body.angular = mul(angle_delta(quat_mul(body.rotation, inverse(body.previous_rotation))), 1.f / dt);
        }
        const auto rub = [&](Vec3 normal, float weight, bool bounces, Vec3 approach) {
            const float incoming = dot(approach, normal);
            const float vn = dot(body.velocity, normal);
            const Vec3 tangent = sub(body.velocity, mul(normal, vn));
            const float speed = std::sqrt(square(tangent));
            const float impulse = std::max(-incoming, weight);
            const float friction = std::min(speed, impulse * body.friction);
            body.velocity = mul(tangent, (speed - friction) / std::max(speed, .0001f));
            // No restitution for a resting contact or initial penetration.
            if (bounces && !initial_ && -incoming > 2.f * std::abs(gravity * dt))
                body.velocity = add(body.velocity, mul(normal, -incoming * body.restitution));
        };
        // The weight presses on a floor and on the top of a rail, not on a wall.
        const float weight = std::abs(gravity * dt);
        // The rest of the body goes on into the wall after the first touch. A bounce in each step would throw him back.
        if (body.leaning) rub(body.side, weight * std::max(0.f, body.side.z), !body.leant, before);
        if (body.touching) rub(body.normal, weight, true, before);
        // The impact has already bounced in the loose scene. Only the relative
        // motion remains here. A loose surface is never a landing on the level.
        const bool on_prop = !loose_old && body.prop.touching;
        if (on_prop) {
            body.velocity = sub(body.velocity, body.prop.speed);
            rub(body.prop.normal, weight * body.prop.normal.z, false, sub(before, body.prop.speed));
            body.velocity = add(body.velocity, body.prop.speed);
        }
        if (body.leaning || body.touching || on_prop) {
            body.angular = mul(body.angular, .75f);
            supported = true;
            ++resting;
        }
        body.velocity = mul(body.velocity, calm);
        body.angular = mul(body.angular, calm);
        // Translational + rotational kinetic energy per unit mass. Let
        // the constraint island sleep together, never a free-falling limb.
        const float energy = .5f * (square(body.velocity) +
                                    square(body.angular) * body.inverse_mass / body.inverse_inertia);
        if (energy > body.sleep_energy) stable = false;
    }
    initial_ = false;
    // One hand on a rail counts for less than a body on the ground.
    resting_time_ = !resting || ragdoll_open ? 0 : resting_time_ + (4 * resting >= bodies_.size() ? dt : dt / 3);
    quiet_time_ = stable && supported ? quiet_time_ + dt : 0;
    asleep_ = quiet_time_ >= kWakeSeconds;
}

void MeRagdoll::advance(World& w, Object* component, const SkelMesh& mesh, float dt,
                         std::vector<BoneXform>& local) {
    touches_.clear();
    if (!active_ || dt <= 0 || local.size() != by_bone_.size() || local.size() != mesh.bones.size()) return;
    if (!asleep_) {
        heard_ = w.get_bool(component, "bNotifyRigidBodyCollision");
        if (const auto first = std::find_if(by_bone_.begin(), by_bone_.end(), [](int body) { return body >= 0; }); heard_ && first != by_bone_.end()) kept_ = bodies_[*first].velocity;
        const float gravity = actor_gravity_z(w, component->outer);
        constexpr float step_time = 1.f / 60.f;
        pending_ += std::min(dt, .1f);
        if (pending_ + 1.e-6f >= step_time) {
            for (auto& j : joints_) {
                // A thin bar between two parts that hold together. The solver has no way round it, so one of them passes.
                auto &outer = bodies_[j.child], &inner = bodies_[j.parent];
                j.torn = square(j.gap(outer, inner)) < kTorn * kTorn ? 0 : j.torn + pending_;
                if (j.torn < kTornSeconds) continue;
                j.torn = 0;
                auto& part = outer.loose ? inner : outer;
                part.loose = true;
                part.side = {};
            }
            for (auto& body : bodies_) if (!body.loose && !ragdoll_open) body.beside(component->outer, origin_, pending_);
        }
        while (pending_ + 1.e-6f >= step_time && !asleep_) {
            step(component->outer, gravity, step_time);
            pending_ -= step_time;
        }
    }
    if (!loose_old) for (auto& body : bodies_) body.prop = {};
    BoneXform frame;
    if (!mesh_frame(w, component, mesh, frame)) return;
    const Vec3 off = sub(frame.pos, origin_);
    const Quat inv = inverse(frame.rot);
    for (size_t i = 0; i < local.size(); ++i) {
        const int parent = mesh.bones[i].parent;
        const BoneXform base = parent >= 0 && size_t(parent) < i ? composed_[parent] : BoneXform{};
        if (by_bone_[i] >= 0) {
            const auto& body = bodies_[by_bone_[i]];
            const auto bone = sub(body.position, quat_rotate(body.rotation, body.center));
            const Quat q = inverse(base.rot);
            local[i].pos = quat_rotate(q, sub(quat_rotate(inv, sub(bone, off)), base.pos));
            local[i].rot = quat_normalize(quat_mul(q, quat_mul(inv, body.rotation)));
        }
        composed_[i] = xform_mul(base, local[i]);
    }
}

}  // namespace amr
