#include "me_rigid_body.h"
#include "me_body_pairs.h"
#include "me_force_field.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "animtree.h"
#include "collision.h"
#include "detmath.h"
#include "kismet.h"
#include "me_parkour.h"
#include "me_ragdoll.h"
#include "me_trace.h"
#include "me_world.h"
#include "natives_engine.h"
#include "particle_source.h"
#include "perf.h"
#include "world.h"

namespace amr {
bool loose_old = std::getenv("ME_LOOSE_NEW") == nullptr;
static const Vec3 kMiddle{};  // the point of a body that stands for its middle
bool loose_rays_slow = std::getenv("ME_LOOSE_RAYS_SLOW") != nullptr;

namespace {
// Read in the PC executable 58de3df2 unless marked. PhysX default: known from the documentation of the library.
constexpr float kUnits = 50.f;             // world units in a metre
constexpr float kSkin = .025f;             // the shapes are made larger by it (measured on the bounce of a grenade)
constexpr float kStep = .02f;              // longest step, 0x00ac1700
constexpr float kFastestSpin = 7.f;        // PhysX default, measured
constexpr float kSlowestBounce = 2.f;      // PhysX default
constexpr float kWakeSeconds = .4f;        // PhysX default
constexpr int kPasses = 8;
constexpr float kAhead = 3.f * kSkin;      // how far past a corner a ray looks
constexpr float kLongSide = .5f;           // half of it: a shorter box has points close enough together
constexpr int kLooks = 15;                 // a quarter of a second: the level can have changed under a body that hardly moves
constexpr float kPushApart = .5f;          // of what is too deep, in one step: fitted on the first tick of the pile of the storm drain (ME_PILE_PC)

Vec3 add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 mul(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
float length(Vec3 a) { return detmath::sqrt(dot(a, a)); }
Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
Quat inverse(Quat q) { return {-q.x, -q.y, -q.z, q.w}; }

// The inverse of a symmetric matrix.
bool invert(const float m[9], float out[9]) {
    const Vec3 a{m[0], m[1], m[2]}, b{m[3], m[4], m[5]}, c{m[6], m[7], m[8]};
    const Vec3 bc = cross(b, c), ca = cross(c, a), ab = cross(a, b);
    const float det = dot(a, bc);
    if (!(det > 0)) return false;
    const float k = 1.f / det;
    const Vec3 columns[] = {mul(bc, k), mul(ca, k), mul(ab, k)};
    for (int i = 0; i < 3; ++i) {
        out[i] = columns[i].x;
        out[3 + i] = columns[i].y;
        out[6 + i] = columns[i].z;
    }
    return true;
}
// A convex shape is read as the box around it. That is close to the shape when it fills each corner of the box, as a box does,
// or nearly, as a round pole does. A ramp does not.
bool only_boxes(Object* setup) {
    const auto elements = apt::property(setup, "AggGeom").field("ConvexElems");
    for (int i = 0; i < elements.array().num; ++i) {
        const auto corners = elements.element(i).field("VertexData");
        std::vector<Vec3> points;
        for (int k = 0; k < corners.array().num; ++k) points.push_back(corners.element(k).as<Vec3>(PropKind::Struct));
        if (points.empty()) continue;
        Vec3 low = points[0], high = low;
        for (const Vec3 p : points) {
            low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
            high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
        }
        // How far a point stays from a side of the box: 0 on it, 1 on the other side. A thin box may be half a unit off.
        const auto off = [](float v, float side, float other) { return std::max(0.f, std::fabs(v - side) - .5f) / std::max(1.f, std::fabs(other - side)); };
        for (int c = 0; c < 8; ++c) {
            float least = 3.f;
            for (const Vec3 p : points)
                least = std::min(least, off(p.x, c & 1 ? high.x : low.x, c & 1 ? low.x : high.x) + off(p.y, c & 2 ? high.y : low.y, c & 2 ? low.y : high.y) +
                                            off(p.z, c & 4 ? high.z : low.z, c & 4 ? low.z : high.z));
            if (least > .32f) return false;  // a circle in its square: .29
        }
    }
    return true;
}
}  // namespace

// The shapes of a body, with the scale of the component. Creation on the PC: 0x00bd9c20.
bool MeRigidBodies::Body::read(Object* setup, float scale, Vec3 drawn_middle, Vec3 drawn_half, Vec3 stretch) {
    const auto material = setup ? apt::property(setup, "PhysMaterial").object() : nullptr;
    const auto value = [&](const char* name, float fallback) {
        return material ? apt::property(material, name).as<float>(PropKind::Float, fallback) : fallback;
    };
    friction = value("Friction", .7f);
    restitution = value("Restitution", .3f);
    linear_damping = value("LinearDamping", .01f);
    angular_damping = value("AngularDamping", 0.f);
    if (setup && apt::property(setup, "SleepFamily").as<uint8_t>(PropKind::Byte) == 1) sleep_energy = .01f;

    struct Solid { float mass; Vec3 moment, x, y, z; };
    std::vector<Solid> solids;
    float mass = 0;
    const float to_metres = scale / kUnits;
    // A box of an actor that is drawn longer on one side is longer too. A ball stays round.
    const auto drawn = [&](Vec3 v) { return Vec3{v.x * stretch.x, v.y * stretch.y, v.z * stretch.z}; };
    const auto box = [&](Shape& s, Solid& solid, float x, float y, float z) {
        s.x = mul(solid.x, x);
        s.y = mul(solid.y, y);
        s.z = mul(solid.z, z);
        solid.mass = 8.f * x * y * z;
        solid.moment = {(y * y + z * z) / 3.f, (x * x + z * z) / 3.f, (x * x + y * y) / 3.f};
    };
    const auto keep = [&](const Shape& s, const Solid& solid) {
        if (!(solid.mass > 0)) return false;
        center = add(center, mul(s.center, solid.mass));
        mass += solid.mass;
        shapes.push_back(s);
        solids.push_back(solid);
        return true;
    };
    if (!setup) {
        Shape s;
        s.center = mul(drawn_middle, to_metres);
        Solid solid{0, {}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        box(s, solid, drawn_half.x * to_metres + kSkin, drawn_half.y * to_metres + kSkin, drawn_half.z * to_metres + kSkin);
        if (!keep(s, solid)) return false;
    }
    const auto geometry = apt::property(setup, "AggGeom");
    for (const char* kind : {"SphereElems", "BoxElems", "SphylElems"}) {
        if (!setup) break;
        const auto elements = geometry.field(kind);
        for (int i = 0; i < elements.array().num; ++i) {
            const auto element = elements.element(i);
            if (element.field("bNoRBCollision").flag()) continue;
            const auto matrix = element.field("TM");
            const auto axis = [&](const char* key) { return matrix.field(key).as<Vec3>(PropKind::Struct); };
            const auto size = [&](const char* key) { return element.field(key).as<float>(PropKind::Float) * to_metres; };
            Shape s;
            s.center = mul(drawn(axis("WPlane")), to_metres);
            Solid solid{0, {}, axis("XPlane"), axis("YPlane"), axis("ZPlane")};
            if (kind[0] == 'B') {
                const auto half = [&](const char* key, Vec3 along) { return .5f * size(key) * length(drawn(along)) + kSkin; };
                box(s, solid, half("X", solid.x), half("Y", solid.y), half("Z", solid.z));
            } else {
                const float r = s.radius = size("Radius") + kSkin, h = kind[3] == 'e' ? 0.f : .5f * size("Length");
                s.z = mul(solid.z, h);
                const float tube = 2.f * h, caps = 4.f * r / 3.f;
                solid.mass = 3.14159265f * r * r * (tube + caps);
                const float side = (tube * (r * r / 4.f + h * h / 3.f) + caps * (.4f * r * r + h * h + .75f * h * r)) / (tube + caps);
                solid.moment = {side, side, (tube * r * r / 2.f + caps * .4f * r * r) / (tube + caps)};
            }
            if (!keep(s, solid)) return false;
        }
    }
    // A convex shape is taken as the box around its corners.
    if (setup) {
        const auto elements = geometry.field("ConvexElems");
        for (int i = 0; i < elements.array().num; ++i) {
            const auto corners = elements.element(i).field("VertexData");
            if (!corners.array().num) continue;
            Vec3 low = corners.element(0).as<Vec3>(PropKind::Struct), high = low;
            for (int k = 1; k < corners.array().num; ++k) {
                const auto p = corners.element(k).as<Vec3>(PropKind::Struct);
                low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
                high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
            }
            const Vec3 half = mul(drawn(sub(high, low)), .5f * to_metres);
            Shape s;
            s.center = mul(drawn(add(low, high)), .5f * to_metres);
            Solid solid{0, {}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
            box(s, solid, half.x + kSkin, half.y + kSkin, half.z + kSkin);
            if (!keep(s, solid)) return false;
        }
    }
    if (shapes.empty()) return false;
    this->mass = detmath::pow(mass, .75f) * std::clamp(setup ? apt::property(setup, "MassScale").as<float>(PropKind::Float, 1.f) : 1.f, .01f, 100.f);
    center = mul(center, 1.f / mass);
    float total[9]{};
    reach = 0;
    for (size_t i = 0; i < shapes.size(); ++i) {
        auto& s = shapes[i];
        const auto& solid = solids[i];
        s.center = sub(s.center, center);
        reach = std::max(reach, length(s.center) + s.radius + length(add(add(s.x, s.y), s.z)));
        const Vec3 axes[] = {solid.x, solid.y, solid.z};
        const float moments[] = {solid.moment.x, solid.moment.y, solid.moment.z}, share = solid.mass / mass;
        const float c[] = {s.center.x, s.center.y, s.center.z}, far = dot(s.center, s.center);
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 3; ++col) {
                float sum = (row == col ? far : 0.f) - c[row] * c[col];
                for (int k = 0; k < 3; ++k) {
                    const float a[] = {axes[k].x, axes[k].y, axes[k].z};
                    sum += moments[k] * a[row] * a[col];
                }
                total[3 * row + col] += share * sum;
            }
    }
    return invert(total, inertia);
}

Vec3 MeRigidBodies::Body::bone() const { return sub(position, quat_rotate(rotation, center)); }

Vec3 MeRigidBodies::Body::speed_at(Vec3 arm) const { return add(velocity, cross(angular, arm)); }

void MeRigidBodies::Body::bounds(Vec3* middle, Vec3* half) const {
    Vec3 low{1.e9f, 1.e9f, 1.e9f}, high{-1.e9f, -1.e9f, -1.e9f};
    for (const auto& s : shapes) {
        const Vec3 at = add(position, quat_rotate(rotation, s.center));
        float wide[3] = {s.radius, s.radius, s.radius};
        for (const Vec3& axis : {s.x, s.y, s.z}) {
            const float much = length(axis);
            if (!(much > 0)) continue;
            // The sides of a box hold the skin of the scene, the bounds do not.
            const Vec3 way = quat_rotate(rotation, mul(axis, s.radius > 0 ? 1.f : std::max(0.f, much - kSkin) / much));
            wide[0] += std::fabs(way.x), wide[1] += std::fabs(way.y), wide[2] += std::fabs(way.z);
        }
        if (s.radius > 0) for (float& side : wide) side -= kSkin;
        low = {std::min(low.x, at.x - wide[0]), std::min(low.y, at.y - wide[1]), std::min(low.z, at.z - wide[2])};
        high = {std::max(high.x, at.x + wide[0]), std::max(high.y, at.y + wide[1]), std::max(high.z, at.z + wide[2])};
    }
    *middle = mul(add(low, high), .5f * kUnits);
    *half = mul(sub(high, low), .5f * kUnits);
}

Vec3 MeRigidBodies::Body::turn(Vec3 torque) const {
    const Vec3 local = quat_rotate(inverse(rotation), torque);
    const float* m = inertia;
    return quat_rotate(rotation, {m[0] * local.x + m[1] * local.y + m[2] * local.z,
                                  m[3] * local.x + m[4] * local.y + m[5] * local.z,
                                  m[6] * local.x + m[7] * local.y + m[8] * local.z});
}

void MeRigidBodies::Body::push(Vec3 impulse, Vec3 at, bool speed) {
    const Vec3 change = mul(impulse, speed ? 1.f / kUnits : 1.f / (kUnits * mass)), torque = cross(sub(mul(at, 1.f / kUnits), position), change);
    const Vec3 spin = turn(torque);
    velocity = add(velocity, change);
    angular = add(angular, spin);
    pushed = add(pushed, change);
    twisted = add(twisted, spin);
    asleep = false;
    quiet = 0;
}

// One step of the scene. The order was found with two recordings of a grenade: speed first, then place. The contacts
// are those at the start of the step, and the turn of the step is the one the contact gives, not yet cut to the limit.
void MeRigidBodies::Body::step(float gravity, float dt, std::vector<Plane>& planes) {
    Work work;
    begin(gravity, dt, planes, work);
    for (int i = 0; i < (work.count > 1 ? kPasses : 1); ++i) pass(work);
    end(dt, work);
    if (quiet >= kWakeSeconds) rest();
}

void MeRigidBodies::Body::rest() {
    asleep = true;
    velocity = angular = {};
}

void MeRigidBodies::Body::begin(float gravity, float dt, std::vector<Plane>& planes, Work& work) {
    if (const float spin = length(angular); spin > kFastestSpin) angular = mul(angular, kFastestSpin / spin);
    velocity.z += gravity * dt;
    if (driven.x != 0 || driven.y != 0 || driven.z != 0) velocity = add(velocity, mul(driven, dt));
    if (turned.x != 0 || turned.y != 0 || turned.z != 0) angular = add(angular, mul(turned, dt));
    velocity = mul(velocity, 1.f - linear_damping * dt);
    angular = mul(angular, 1.f - angular_damping * dt);

    auto& contacts = work.contacts;
    int& count = work.count;
    Vec3& correction = work.correction;
    struck = false;
    for (auto& plane : planes) {
        plane.pushed = 0;
        float deepest = 0;
        const float middle = dot(sub(position, plane.at), plane.normal);
        const bool passes = (!plane.arm || plane.arm == &kMiddle) && middle + dot(sub(velocity, plane.speed), plane.normal) * dt < 0;  // the PC could go through
        const auto meet = [&](Vec3 arm) {
            const float depth = -(middle + dot(arm, plane.normal));
            if ((depth <= -plane.skin && !passes) || count == Work::kContacts) return;
            deepest = std::max(deepest, depth);
            const float closing = -dot(sub(speed_at(arm), plane.speed), plane.normal);
            if (closing > kSlowestBounce) struck = true;
            const float arriving = closing + dot(add(pushed, cross(twisted, arm)), plane.normal);
            contacts[count++] = {arm, plane.normal, arriving > kSlowestBounce ? restitution * arriving : 0.f, 0, {}, plane.speed, &plane};
        };
        if (plane.arm) meet(*plane.arm);
        else for (const auto& s : shapes) {
            const bool box = s.radius == 0, ball = !box && !dot(s.z, s.z);
            for (int corner = 0; corner < (box ? 8 : ball ? 1 : 2); ++corner) {
                Vec3 p = add(s.center, mul(s.z, corner & 1 ? 1.f : -1.f));
                if (box) p = add(p, add(mul(s.x, corner & 2 ? 1.f : -1.f), mul(s.y, corner & 4 ? 1.f : -1.f)));
                meet(sub(quat_rotate(rotation, p), mul(plane.normal, s.radius)));
            }
        }
        if (deepest > kSkin) {
            const float out = .2f * (deepest - kSkin);  // several corners on one wall ask for the same way out once
            correction = add(correction, mul(plane.normal, plane.arm ? std::max(0.f, out - dot(correction, plane.normal)) : out));
        }
    }
    work.pushed = pushed;
    work.twisted = twisted;
    pushed = twisted = {};
}

void MeRigidBodies::Body::pass(Work& work) {
    using Contact = Work::Contact;
    const auto push = [&](const Contact& c, Vec3 impulse) {
        velocity = add(velocity, impulse);
        angular = add(angular, turn(cross(c.arm, impulse)));
    };
    const auto weight = [&](const Contact& c, Vec3 way) { return 1.f + dot(cross(turn(cross(c.arm, way)), c.arm), way); };
    for (int i = 0; i < work.count; ++i) {
        auto& c = work.contacts[i];
        const float wanted = (c.target - dot(sub(speed_at(c.arm), c.speed), c.normal)) / weight(c, c.normal);
        const float pushed = std::max(0.f, c.pushed + wanted);
        push(c, mul(c.normal, pushed - c.pushed));
        c.pushed = pushed;
        const Vec3 slip = sub(speed_at(c.arm), c.speed), along = sub(slip, mul(c.normal, dot(slip, c.normal)));
        const float fast = length(along);
        if (fast < 1.e-6f) continue;
        const Vec3 way = mul(along, 1.f / fast);
        Vec3 rubbed = sub(c.rubbed, mul(way, fast / weight(c, way)));
        const float most = friction * c.pushed, much = length(rubbed);
        if (much > most) rubbed = mul(rubbed, most / much);
        push(c, sub(rubbed, c.rubbed));
        c.rubbed = rubbed;
    }
}

void MeRigidBodies::Body::end(float dt, Work& work) {
    for (int i = 0; i < work.count; ++i) work.contacts[i].plane->pushed += work.contacts[i].pushed;

    position = add(position, mul(velocity, dt));
    // An overlap as deep as the skin stays. A deeper one is pushed out slowly, a bounce ends it by itself. Not read.
    if (!struck) position = add(position, work.correction);
    if (const float spin = length(angular); spin > 0) {
        const float half = .5f * spin * dt, k = detmath::sin(half) / spin;
        rotation = quat_normalize(quat_mul({angular.x * k, angular.y * k, angular.z * k, detmath::cos(half)}, rotation));
    }
    // Energy for a mass of one. In the air it never sleeps.
    const Vec3 local = quat_rotate(inverse(rotation), angular);
    const float energy = .5f * (dot(velocity, velocity) + dot(local, local) * reach * reach * .4f);
    quiet = (work.count || work.held) && energy < sleep_energy ? quiet + dt : 0;
}

bool MeRigidBodies::drives(World& w, const Object* actor) {
    if (!actor || w.get_byte(const_cast<Object*>(actor), "Physics") != 10) return false;
    const auto& lk = w.linker();
    const auto *grenade = lk.find_class("TdGame.TdProj_Grenade"), *pickup = lk.find_class("TdGame.TdPickup");
    return (grenade && actor->is_a(grenade)) || (pickup && actor->is_a(pickup));
}

MeRigidBodies::Body* MeRigidBodies::find(Object* component) {
    const auto it = bodies_.find(component);
    return it == bodies_.end() ? nullptr : &it->second.body;
}

Object* MeRigidBodies::part(const Object* actor) const {
    for (const auto& [component, entry] : bodies_)
        if (entry.actor == actor) return component;
    return nullptr;
}

void MeRigidBodies::list(Object* component, Entry& entry) {
    if (!entry.listed) awake_.push_back(component);
    entry.listed = true;
    entry.body.still = 0;
}

// Never the same number twice, also after a restart from a checkpoint.
static uint64_t next_number() {
    static uint64_t last = 0;
    return ++last;
}

MeRigidBodies::Body* MeRigidBodies::keep(Object* component, Entry&& entry) {
    entry.body.made = entry.body.still = next_number();
    entry.last = entry.before = mul(entry.body.velocity, kUnits);
    entry.body.asleep = length(entry.body.velocity) <= .0001f;
    auto& made = bodies_.emplace(component, std::move(entry)).first->second;
    if (!made.body.asleep) list(component, made);
    return &made.body;
}

void MeRigidBodies::wake(Object* component) {
    const auto it = bodies_.find(component);
    if (it == bodies_.end()) return;
    auto& entry = it->second;
    if (!entry.listed) entry.last = entry.before = {};
    entry.body.asleep = false;
    entry.body.quiet = 0;
    entry.moving = true;
    list(component, entry);
}

void MeRigidBodies::sleep(World& w, Object* component) {
    const auto it = bodies_.find(component);
    if (it == bodies_.end()) return;
    auto& entry = it->second;
    auto& body = entry.body;
    body.asleep = true;
    body.velocity = body.angular = body.pushed = body.twisted = {};
    if (!entry.prop) return;
    entry.moving = false;  // the actor already stands where the body does
    w.set_vec(entry.actor, "Velocity", {});
    w.set_vec(entry.actor, "AngularVelocity", {});
}

// A prop that nobody moved needs no body: it was only asked where it is.
bool MeRigidBodies::leave(Object* component) {
    const auto it = bodies_.find(component);
    if (it == bodies_.end() || !it->second.prop || !it->second.body.asleep || it->second.listed) return false;
    bodies_.erase(it);
    return true;
}

void MeRigidBodies::remove(const Object* actor) {
    for (auto it = bodies_.begin(); it != bodies_.end();) {
        if (it->second.actor != actor) {
            ++it;
            continue;
        }
        awake_.erase(std::remove(awake_.begin(), awake_.end(), it->first), awake_.end());
        it = bodies_.erase(it);
    }
    fixed_.erase(const_cast<Object*>(actor));
}

void MeRigidBodies::remove(const ObjectSet& unloaded) {
    moved_.clear();
    fixed_.clear();
    props_.clear();
    movers_.clear();
    known_ = 0;
    near_ = 0;
    for (auto& [component, entry] : bodies_) entry.looks = 0, entry.walls.clear();
    const auto gone = [&](Object* component) {
        const auto it = bodies_.find(component);
        return it == bodies_.end() || unloaded.count(component) || unloaded.count(it->second.actor);
    };
    awake_.erase(std::remove_if(awake_.begin(), awake_.end(), gone), awake_.end());
    for (auto it = bodies_.begin(); it != bodies_.end();) it = gone(it->first) ? bodies_.erase(it) : std::next(it);
}

void MeRigidBodies::blast(World& w, Object* component, Object* whole, Vec3 origin, float radius, float strength, bool fades, bool speed) {
    if (w.get_bool(component, "bIgnoreRadialImpulse")) return;
    const bool had = find(component);
    auto* body = of(w, component, whole);
    if (!body) return;
    const Vec3 push = me_radial_impulse(origin, radius, strength, fades, body->position);
    if (push.x == 0.f && push.y == 0.f && push.z == 0.f) {
        if (!had) leave(component);
        return;
    }
    body->velocity = add(body->velocity, speed ? push : mul(push, 1.f / body->mass));
    wake(component);
}

// A KAsset lies where the level put it until a blast reaches it. One that hangs on the world stays: as a box it would fall.
static bool is_loose_asset(World& w, Object* asset) {
    const auto joints = apt::property(asset, "ConstraintSetup"), bodies = apt::property(asset, "BodySetup");
    for (int i = 0; i < joints.array().num; ++i)
        for (const char* side : {"ConstraintBone1", "ConstraintBone2"})
            if (w.get_name(joints.element(i).object(), side).none()) return false;
    for (int i = 0; i < bodies.array().num; ++i)
        if (w.get_bool(bodies.element(i).object(), "bFixed")) return false;
    return true;
}

// Half the largest box of a physics asset, in the units of the mesh.
static Vec3 largest_box(Object* asset) {
    Vec3 half{};
    const auto bodies = apt::property(asset, "BodySetup");
    for (int i = 0; i < bodies.array().num; ++i) {
        const auto boxes = apt::property(bodies.element(i).object(), "AggGeom").field("BoxElems");
        for (int k = 0; k < boxes.array().num; ++k) {
            const auto side = [&](const char* name) { return .5f * boxes.element(k).field(name).as<float>(PropKind::Float); };
            const Vec3 box{side("X"), side("Y"), side("Z")};
            if (box.x * box.y * box.z > half.x * half.y * half.z) half = box;
        }
    }
    return half;
}

// A prop that hangs on a joint of the level would fall: joints are not simulated.
static bool is_jointed(World& w, const Object* actor) {
    const auto* kind = w.linker().find_class("Engine.RB_ConstraintActor");
    size_t cursor = 0;
    while (auto* joint = kind ? w.next_actor_of_class(kind, &cursor) : nullptr)
        if (w.get_object(joint, "ConstraintActor1") == actor || w.get_object(joint, "ConstraintActor2") == actor) return true;
    return false;
}

// The actor that a component of a loose prop belongs to. A component of a level does not have its Owner set.
static Object* prop_of(World& w, Object* component) {
    auto* owner = component ? w.get_object(component, "Owner") : nullptr;
    const auto* actor = w.linker().find_class("Engine.Actor");
    if (!owner && component && component->outer && actor && component->outer->is_a(actor)) owner = component->outer;
    return owner && !owner->is_a(w.pawn_class()) ? owner : nullptr;
}

bool MeRigidBodies::moves(World& w, const Object* actor) {
    if (drives(w, actor)) return true;
    if (loose_old || !actor || w.get_byte(const_cast<Object*>(actor), "Physics") != 10) return false;
    const auto &lk = w.linker();
    const auto *prop = lk.find_class("Engine.KActor"), *asset = lk.find_class("Engine.KAsset");
    return (prop && actor->is_a(prop)) || (asset && actor->is_a(asset));
}

// An actor can stand away from the origin of its mesh: the mesh is moved by PrePivot before it is made larger and turned.
static Vec3 pivot_of(World& w, Object* actor) {
    const Vec3 p = w.get_vec(actor, "PrePivot"), s = w.get_vec(actor, "DrawScale3D");
    return mul({p.x * s.x, p.y * s.y, p.z * s.z}, w.get_float(actor, "DrawScale") / kUnits);
}

MeRigidBodies::Body* MeRigidBodies::of(World& w, Object* component, Object* whole) {
    if (auto* body = find(component)) return body;
    if (!whole && !loose_old) {
        whole = prop_of(w, component);
        if (whole && drives(w, whole)) whole = nullptr;
    }
    auto* actor = whole ? whole : component ? w.get_object(component, "Owner") : nullptr;
    if (whole && (!w.is_live(whole) || w.get_byte(whole, "Physics") != 10 || (!loose_old && is_jointed(w, whole)))) return nullptr;
    auto* asset = w.is_live(actor) ? w.get_object(component, "PhysicsAsset") : nullptr;
    if (whole && w.prop_of(component, "StaticMesh")) {
        // A loose thing of the level: the shapes are those of its static mesh, the actor stands where the mesh does.
        auto* mesh = w.get_object(component, "StaticMesh");
        auto* setup = mesh ? w.linker().find_export_child(mesh, names().make("RB_BodySetup")) : nullptr;
        Entry entry;
        entry.actor = actor;
        entry.drawn = Quat{0, 0, 0, 1};
        entry.prop = true;
        auto& body = entry.body;
        const Vec3 one = w.get_vec(actor, "DrawScale3D"), two = w.get_vec(component, "Scale3D");
        if (!setup || !body.read(setup, w.get_float(component, "Scale") * w.get_float(actor, "DrawScale"), {}, {}, {one.x * two.x, one.y * two.y, one.z * two.z})) return nullptr;
        body.center = sub(body.center, pivot_of(w, actor));
        if (auto* material = w.get_object(component, "PhysMaterialOverride")) {
            body.friction = w.get_float(material, "Friction");
            body.restitution = w.get_float(material, "Restitution");
            body.linear_damping = w.get_float(material, "LinearDamping");
            body.angular_damping = w.get_float(material, "AngularDamping");
        }
        body.rotation = quat_normalize(quat_from_rot(w.get_rot(actor, "Rotation")));
        body.position = add(mul(w.get_vec(actor, "Location"), 1.f / kUnits), quat_rotate(body.rotation, body.center));
        body.velocity = mul(w.get_vec(actor, "Velocity"), 1.f / kUnits);
        return keep(component, std::move(entry));
    }
    const bool stiff = whole && asset && is_loose_asset(w, asset);
    if (!asset || !(stiff || drives(w, actor))) return nullptr;
    if (stiff) {
        Entry entry;
        entry.actor = actor;
        entry.drawn = Quat{0, 0, 0, 1};
        // Nobody kept the mesh of a level prop when its package closed: asking for it here is an error that stops the game.
        // The skeleton of the mesh is not on the console, so the place of each shape is unknown: the largest one stands for all,
        // on the origin of the actor. The level puts that origin on the floor.
        const Vec3 half = largest_box(asset);
        if (!entry.body.read(nullptr, w.get_float(component, "Scale") * w.get_vec(component, "Scale3D").x, {0, 0, half.z}, half)) return nullptr;
        entry.body.rotation = quat_normalize(quat_mul(quat_from_rot(w.get_rot(actor, "Rotation")), quat_from_rot(w.get_rot(component, "Rotation"))));
        entry.body.position = add(mul(w.get_vec(actor, "Location"), 1.f / kUnits), quat_rotate(entry.body.rotation, entry.body.center));
        entry.body.velocity = mul(w.get_vec(actor, "Velocity"), 1.f / kUnits);
        return keep(component, std::move(entry));
    }
    const auto* mesh = animtree_cached_mesh(w.linker(), w.get_object(component, "SkeletalMesh"));
    if (!mesh || mesh->bones.empty()) return nullptr;
    // The packages of the weapons are not on the console: their asset is a name without content. The box of the drawn
    // mesh is close to the box of the asset. The importer of the engine made that box twice as large, but added only a
    // tenth below (Y in the axes of the mesh). The second body of the Minimi, on a joint, is left out.
    const Vec3 middle = mesh->bounds_origin, wide = mesh->bounds_extent;
    const float half_y = wide.y / 1.55f;
    const Vec3 drawn_middle{middle.x, middle.y + wide.y - 2.f * half_y, middle.z}, drawn_half{.5f * wide.x, half_y, .5f * wide.z};
    auto* setup = apt::property(asset, "BodySetup").element(0).object();
    Entry entry;
    entry.actor = actor;
    const Vec3 scale = w.get_vec(component, "Scale3D");
    if (!entry.body.read(setup, w.get_float(component, "Scale") * scale.x, drawn_middle, drawn_half)) return nullptr;
    const auto name = setup ? names().str(w.get_name(setup, "BoneName")) : mesh->bones[0].name;
    size_t bone = 0;
    while (bone < mesh->bones.size() && mesh->bones[bone].name != name) ++bone;
    if (bone == mesh->bones.size()) return nullptr;
    BoneXform rest = mesh->bones[bone].ref;
    for (int up = mesh->bones[bone].parent; up >= 0; up = mesh->bones[up].parent) rest = xform_mul(mesh->bones[up].ref, rest);
    const auto* r = mesh->rot_origin;
    const Quat origin = quat_from_rot({r[0], r[1], r[2]});
    entry.drawn = quat_mul(origin, rest.rot);
    entry.body.rotation = quat_normalize(quat_mul(quat_from_rot(w.get_rot(actor, "Rotation")),
                                                  quat_mul(quat_from_rot(w.get_rot(component, "Rotation")), entry.drawn)));
    entry.body.position = add(mul(w.get_vec(actor, "Location"), 1.f / kUnits), quat_rotate(entry.body.rotation, entry.body.center));
    entry.body.velocity = mul(w.get_vec(actor, "Velocity"), 1.f / kUnits);
    const auto* pickup = w.linker().find_class("TdGame.TdPickup");
    entry.before_scene = pickup && actor->is_a(pickup);
    return keep(component, std::move(entry));
}

// SetRBPosition and SetRBRotation move the bone. A turn leaves the bone where it is.
void MeRigidBodies::place(World& w, Object* component, const Vec3* at, const Rot3* rotation) {
    const bool had = find(component);
    auto* body = of(w, component);
    if (!body) return;
    Vec3 bone = at ? mul(*at, 1.f / kUnits) : body->bone();
    if (rotation) body->rotation = quat_from_rot(*rotation);
    body->position = add(bone, quat_rotate(body->rotation, body->center));
    auto& entry = bodies_.find(component)->second;
    if (entry.prop) {  // as the script gave it: a turn that goes through the body and back loses a unit
        if (at) w.set_vec(entry.actor, "Location", *at);
        if (rotation) w.set_rot(entry.actor, "Rotation", *rotation);
        if (!had) leave(component);  // KActor.Reset puts each prop of the level back
        return;
    }
    entry.moving = true;  // one that sleeps shows its new place once
    list(component, entry);
}

// A rail under a long board lies between the points of its edges, and no ray to them meets it. So two lines along the lower
// face are followed from both ends. Where one runs into the level, a ray from inside the board finds the top of what is there.
void MeRigidBodies::find_bars(Member& member, size_t first) {
    auto& entry = *member.entry;
    const auto& body = entry.body;
    entry.bars.clear();
    const auto meets = [&](Vec3 from, Vec3 to, SweepHit& hit) {
        ++rays_;
        return me_trace::body_ray(entry.actor, member.component, mul(add(body.position, from), kUnits), mul(add(body.position, to), kUnits), hit, &member.filter, member.batch);
    };
    for (const auto& s : body.shapes) {
        if (s.radius > 0) continue;
        const Vec3 axes[] = {quat_rotate(body.rotation, s.x), quat_rotate(body.rotation, s.y), quat_rotate(body.rotation, s.z)};
        int under = 0;
        for (int i = 1; i < 3; ++i)
            if (std::fabs(axes[i].z) * length(axes[under]) > std::fabs(axes[under].z) * length(axes[i])) under = i;
        int along = (under + 1) % 3, across = (under + 2) % 3;
        if (length(axes[along]) < length(axes[across])) std::swap(along, across);
        if (length(axes[along]) < kLongSide) continue;
        const Vec3 center = quat_rotate(body.rotation, s.center), half = axes[along], down = axes[under].z < 0 ? axes[under] : mul(axes[under], -1.f);
        if (!(length(down) > 0)) continue;  // flat: no lower face
        const Vec3 out = mul(down, 1.f / length(down)), ahead = mul(half, .1f / length(half));
        for (const float side : {-.9f, .9f}) {
            const Vec3 line = add(center, mul(axes[across], side)), face = add(line, down), low = add(face, mul(out, kSkin));
            for (const float way : {1.f, -1.f}) {
                SweepHit hit{}, top{};
                if (!meets(add(low, mul(half, -way)), add(low, mul(half, way)), hit) || !(hit.time > 0)) continue;
                const float place = way * (2.f * hit.time - 1.f);
                // A little farther along, so that it is over the thing and not beside it.
                for (const float more : {.1f, .4f}) {
                    const Vec3 beside = add(mul(half, place), mul(ahead, way * more));
                    if (!meets(add(line, beside), add(add(face, beside), mul(out, kAhead)), top) || !(top.time > 0)) continue;
                    if (std::fabs(dot(top.normal, out)) < .7f) continue;
                    const bool hull = top.source == CollisionSource::Convex || top.source == CollisionSource::Box;
                    entry.walls.push_back({mul(top.location, 1.f / kUnits), dot(top.normal, out) > 0 ? mul(top.normal, -1.f) : top.normal, first + entry.bars.size(), hull ? kSkin : 0.f, top.actor, top.component});
                    entry.bars.push_back(quat_rotate(inverse(body.rotation), add(face, beside)));
                    break;
                }
            }
        }
    }
}

// What the corners and the edges of a prop run into: a ray from its middle to each point. A door in its frame touches walls
// on several sides at once, which the two rays of a small body cannot see.
void MeRigidBodies::touch(Member& member, float h) {
    const auto& body = member.entry->body;
    auto& arms = member.arms;
    arms.clear();
    for (const auto& s : body.shapes) {
        if (s.radius > 0) continue;
        const Vec3 axes[] = {s.x, s.y, s.z};
        for (int along = 0; along < 3; ++along)
            for (int side = 0; side < 4; ++side) {
                const Vec3 edge = add(s.center, add(mul(axes[(along + 1) % 3], side & 1 ? 1.f : -1.f), mul(axes[(along + 2) % 3], side & 2 ? 1.f : -1.f)));
                // The ends belong to three edges: only the first one asks for them.
                for (int k = along ? -1 : -2; k <= (along ? 1 : 2); ++k) arms.push_back(quat_rotate(body.rotation, add(edge, mul(axes[along], .5f * float(k)))));
            }
    }
    // A ball and the two ends of a capsule look along the axes of the world.
    const size_t corners = arms.size();
    member.rounds.clear();
    for (const auto& s : body.shapes)
        for (int end = 0; s.radius > 0 && end < (dot(s.z, s.z) > 0 ? 2 : 1); ++end) {
            const Vec3 middle = quat_rotate(body.rotation, add(s.center, mul(s.z, end ? 1.f : -1.f)));
            for (const Vec3 way : {Vec3{0, 0, -1}, Vec3{0, 0, 1}, Vec3{1, 0, 0}, Vec3{-1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, -1, 0}}) {
                arms.push_back(add(middle, mul(way, s.radius)));
                member.rounds.push_back({middle, s.radius});
            }
        }
    const size_t own = arms.size();
    auto& entry = *member.entry;
    if (entry.looks > 0 && !loose_rays_slow) {
        const Quat turned = quat_mul(body.rotation, inverse(entry.looked_turn));
        const float way = length(sub(body.position, entry.looked_from)) + 2.f * length({turned.x, turned.y, turned.z}) * body.reach;
        const auto close = [&](const Moved& m) {
            const Vec3 d = sub(body.position, m.middle);
            const float far = body.reach + kAhead;
            return std::fabs(d.x) < m.half.x + far && std::fabs(d.y) < m.half.y + far && std::fabs(d.z) < m.half.z + far;
        };
        if (way > .5f * kAhead + .75f * entry.ahead || std::any_of(moved_.begin(), moved_.end(), close)) entry.looks = 0;
    }
    if (entry.looks <= 0 || loose_rays_slow) {
        entry.looks = kLooks;
        // As far as its points can go in this tick, so that the second step of the tick needs no look of its own.
        entry.ahead = loose_rays_slow ? 0.f : (length(body.velocity) + length(body.angular) * body.reach) * tick_seconds_;
        entry.looked_from = body.position;
        entry.looked_turn = body.rotation;
        entry.walls.clear();
        const Vec3 from = mul(body.position, kUnits);
        for (size_t i = 0; i < own; ++i) {
            const Vec3 arm = arms[i];
            SweepHit hit{};
            const float far = length(arm);
            if (!(far > 0)) continue;
            ++rays_;
            if (!me_trace::body_ray(entry.actor, member.component, from, add(from, mul(arm, kUnits * (1.f + (kAhead + entry.ahead) / far))), hit, &member.filter, member.batch)) continue;
            if (dot(hit.normal, arm) > 0) hit.normal = mul(hit.normal, -1);
            const bool hull = hit.source == CollisionSource::Convex || hit.source == CollisionSource::Box;
            entry.walls.push_back({mul(hit.location, 1.f / kUnits), hit.normal, i, hull ? kSkin : 0.f, hit.actor, hit.component});
        }
        find_bars(member, own);
    }
    --entry.looks;
    for (const Vec3 bar : entry.bars) arms.push_back(quat_rotate(body.rotation, bar));
    for (const auto& wall : entry.walls)
        if (wall.arm >= corners && wall.arm < own) {  // a ball touches where the surface faces it
            const auto& ball = member.rounds[wall.arm - corners];
            arms[wall.arm] = sub(ball.center, mul(wall.normal, ball.radius));
        }
    for (const auto& wall : entry.walls)
        if (!wall.actor || member.filter(wall.actor)) member.planes.push_back({wall.at, wall.normal, &arms[wall.arm], wall.skin, wall.actor, wall.component});
    // A thing that goes farther in one step than its points look must not have its middle behind a surface: from there no ray
    // finds the way back. The middle stops at it, and in the next step the points that went in are pushed out.
    if (length(body.velocity) * h < kAhead) return;
    SweepHit hit{};
    ++rays_;
    const Vec3 from = mul(body.position, kUnits), way = mul(body.velocity, 1.5f * h);
    if (!me_trace::body_ray(entry.actor, member.component, from, add(from, mul(way, kUnits)), hit, &member.filter, member.batch)) return;
    member.planes.push_back({mul(hit.location, 1.f / kUnits), dot(hit.normal, way) > 0 ? mul(hit.normal, -1) : hit.normal, &kMiddle, kSkin, hit.actor, hit.component});
}

// The surfaces of the level that a body can meet in this step.
void MeRigidBodies::look(Member& member, float h) {
    member.planes.clear();
    if (!member.collides) return;
    auto* geometry = collision_world();
    member.batch = geometry && !loose_rays_slow ? geometry->next_sweep_batch() : 0;
    if (member.entry->prop) touch(member, h);
    else look_ahead(member, h);
    // The surface of a mover pushes with the way that its place in this tick took.
    for (auto& p : member.planes)
        for (const auto& m : moved_) {
            if (m.actor != p.actor) continue;
            const Vec3 at = mul(p.at, kUnits), was = add(m.was, quat_rotate(m.back_turn(), sub(at, m.now)));
            p.speed = mul(sub(at, was), 1.f / (kUnits * tick_seconds_));
        }
}

void MeRigidBodies::look_ahead(Member& member, float h) {
    const auto& body = member.entry->body;
    const Vec3 from = mul(body.position, kUnits);
    const float speed = length(body.velocity);
    const auto ray = [&](Vec3 way, float far) {
        SweepHit hit{};
        ++rays_;
        if (!me_trace::body_ray(member.entry->actor, member.component, from, add(from, mul(way, far * kUnits)), hit, &member.filter, member.batch)) return;
        if (dot(hit.normal, way) > 0) hit.normal = mul(hit.normal, -1);
        for (const auto& p : member.planes)
            if (dot(p.normal, hit.normal) > .99f) return;
        member.planes.push_back({mul(hit.location, 1.f / kUnits), hit.normal, nullptr, 0.f, hit.actor, hit.component});
    };
    ray({0, 0, -1}, body.reach + std::max(0.f, -body.velocity.z) * h + kSkin);
    if (speed > .1f) ray(mul(body.velocity, 1.f / speed), 3.f * body.reach + speed * h);
}

// The loose props and the movers of the level. The walk over all actors is not made in each tick: a new one is known two
// seconds later, and one that something makes in play has its own body at once.
void MeRigidBodies::know_actors(World& w) {
    if (known_ > 0 && !loose_rays_slow) { --known_; return; }
    known_ = 60;
    const auto all = [&](const char* name, std::vector<Object*>& list) {
        list.clear();
        const auto* kind = w.linker().find_class(name);
        size_t cursor = 0;
        while (auto* actor = kind ? w.next_actor_of_class(kind, &cursor) : nullptr) list.push_back(actor);
    };
    all("Engine.KActor", props_);
    all("Engine.InterpActor", movers_);
}

// How far a loose prop reaches from its place. Of the KActors of the game a pole of Stormdrain_boss_Spt reaches farthest, 936 units.
// A BoxMesh of Edge_Pt2_Spt reaches 1,210, but its level gives it no physics and no BlockRigidBody.
constexpr float kPropReach = 1250;

// On the PC every loose prop has its body from the start. Ours gets it when a body that is awake comes near.
void MeRigidBodies::near_props(World& w, float dt) {
    auto& about = about_;
    for (auto* component : awake_)
        if (const auto it = bodies_.find(component); it != bodies_.end() && !it->second.body.asleep) {
            const auto& body = it->second.body;
            about.push_back({mul(body.position, kUnits), (body.reach + length(body.velocity) * dt) * kUnits + kPropReach});
        }
    if (about.empty()) return;
    for (auto* actor : props_) {
        if (!w.is_live(actor) || w.get_byte(actor, "Physics") != 10) continue;
        const Vec3 at = w.get_vec(actor, "Location");
        if (std::none_of(about.begin(), about.end(), [&](const auto& a) { const Vec3 d = sub(at, a.first); return dot(d, d) < a.second * a.second; })) continue;
        auto* component = w.get_object(actor, "StaticMeshComponent");
        if (!component || !w.get_bool(component, "BlockRigidBody")) continue;
        if (const auto it = bodies_.find(component); it != bodies_.end()) {
            // A script can have moved a prop that sleeps.
            const Vec3 d = sub(mul(it->second.body.bone(), kUnits), at);
            if (!it->second.body.asleep || it->second.listed || dot(d, d) < 1.f) continue;
            bodies_.erase(it);
        }
        of(w, component, actor);
    }
}

static MeBodyShape shape_at(const MeRigidBodies::Body& body, const MeRigidBodies::Body::Shape& s) {
    const auto turn = [&](Vec3 v) { return quat_rotate(body.rotation, v); };
    return {add(body.position, turn(s.center)), turn(s.x), turn(s.y), turn(s.z), s.radius};
}

static MeBodyChannels channels_of(World& w, Object* component) {
    MeBodyChannels c;
    c.is = w.get_byte(component, "RBChannel");
    if (const auto* p = w.prop_of(component, "RBCollideWithChannels")) std::memcpy(&c.takes, component->props + p->offset, sizeof c.takes);
    return c;
}

static bool channels_agree(World& w, Object* one, Object* other) { return channels_of(w, one).agree(channels_of(w, other)); }

// The PC gives an `InterpActor` with BlockRigidBody a body that only its track moves. The contact of two boxes finds the short way
// out when one stands in the other, which a ray from the middle cannot.
MeRigidBodies::Entry* MeRigidBodies::mover(World& w, Object* actor) {
    auto* component = w.is_live(actor) ? w.get_object(actor, "StaticMeshComponent") : nullptr;
    if (!component || !w.get_bool(component, "BlockRigidBody") || !w.get_bool(component, "CollideActors") || !w.get_bool(actor, "bCollideActors")) return nullptr;
    auto* mesh = w.get_object(component, "StaticMesh");
    auto& entry = fixed_[actor];
    auto& body = entry.body;
    if (!entry.actor || entry.mesh != mesh) {
        entry = {};
        entry.actor = actor;
        entry.mesh = mesh;
        entry.fixed = true;
        auto* setup = mesh ? w.linker().find_export_child(mesh, names().make("RB_BodySetup")) : nullptr;
        const Vec3 one = w.get_vec(actor, "DrawScale3D"), two = w.get_vec(component, "Scale3D");
        if (!setup || !body.read(setup, w.get_float(component, "Scale") * w.get_float(actor, "DrawScale"), {}, {}, {one.x * two.x, one.y * two.y, one.z * two.z})) body.shapes.clear();
        entry.exact = setup && only_boxes(setup);
        body.center = sub(body.center, pivot_of(w, actor));
        body.mass = 1e30f;
    }
    if (body.shapes.empty()) return nullptr;
    body.rotation = quat_normalize(quat_mul(quat_from_rot(w.get_rot(actor, "Rotation")), quat_from_rot(w.get_rot(component, "Rotation"))));
    body.position = add(mul(w.get_vec(actor, "Location"), 1.f / kUnits), quat_rotate(body.rotation, body.center));
    body.velocity = body.angular = {};
    for (const auto& m : moved_) {
        if (m.actor != actor) continue;
        const auto& back = m.back_turn();
        const Vec3 at = mul(body.position, kUnits), was = add(m.was, quat_rotate(back, sub(at, m.now)));
        body.velocity = mul(sub(at, was), 1.f / (kUnits * tick_seconds_));
        const float side = back.w < 0 ? 2.f : -2.f;  // `back` turns the other way
        body.angular = mul({back.x, back.y, back.z}, side / tick_seconds_);
    }
    body.asleep = !(dot(body.velocity, body.velocity) > 0) && !(dot(body.angular, body.angular) > 0);
    return &entry;
}

// The movers that a body which is awake can touch in this tick.
void MeRigidBodies::near_movers(World& w, float dt) {
    near_ = 0;
    Object* next = nullptr;  // the nearest one whose shapes were not read yet: one in a tick, and until then the rays meet it
    float nearest = 1.e30f;
    const auto add_wall = [&](Object* actor) {
        auto* entry = mover(w, actor);
        if (!entry || !entry->exact) return;
        if (near_ == walls_.size()) walls_.push_back(std::make_unique<Member>());
        auto& m = *walls_[near_++];
        m.component = w.get_object(actor, "StaticMeshComponent");
        m.entry = entry;
        m.channels = channels_of(w, m.component);
        m.work.pushed = m.work.twisted = {};
    };
    for (auto* actor : movers_) {
        if (!w.is_live(actor)) continue;
        const Vec3 at = mul(w.get_vec(actor, "Location"), 1.f / kUnits);
        const auto known = fixed_.find(actor);
        // One that was not read yet can stand this far from its place.
        const bool read = known != fixed_.end() && known->second.mesh;
        const float wide = read ? known->second.body.reach + length(known->second.body.center) : 20.f;
        bool close = false;
        for (auto* component : awake_) {
            const auto it = bodies_.find(component);
            if (it == bodies_.end() || it->second.body.asleep || !it->second.prop) continue;
            const auto& body = it->second.body;
            const Vec3 d = sub(at, body.position);
            const float far = wide + body.reach + length(body.velocity) * dt + kAhead;
            if (!(dot(d, d) < far * far)) continue;
            close = true;
            if (read || dot(d, d) >= nearest) continue;
            auto* its = w.get_object(actor, "StaticMeshComponent");
            if (!its || !w.get_bool(its, "BlockRigidBody")) continue;
            nearest = dot(d, d);
            next = actor;
        }
        if (close && read) add_wall(actor);
    }
    if (next) add_wall(next);
}

void MeRigidBodies::moved(Object* actor, Vec3 at, const Rot3& rotation) {
    for (const auto& m : moved_)
        if (m.actor == actor) return;  // a loop moves its actor twice in one tick
    moved_.push_back({actor, at, rotation});
}

const Quat& MeRigidBodies::Moved::back_turn() const {
    if (!turned) {
        const auto before = quat_normalize(quat_from_rot(turn));
        const auto after = quat_normalize(quat_from_rot(end_turn));
        back = quat_mul(before, inverse(after));
        turned = true;
    }
    return back;
}

// What sleeps where a mover goes wakes.
void MeRigidBodies::wake_by_movers(World& w) {
    const auto still = [&](Moved& m) {
        if (!w.is_live(m.actor)) return true;
        m.now = w.get_vec(m.actor, "Location");
        m.end_turn = w.get_rot(m.actor, "Rotation");
        const Vec3 d = sub(m.now, m.was);
        return dot(d, d) < 1e-8f && std::fabs(m.back_turn().w) > .9999999f;
    };
    moved_.erase(std::remove_if(moved_.begin(), moved_.end(), still), moved_.end());
    if (moved_.empty()) return;
    auto& sleepers = sleepers_;
    sleepers.clear();
    size_t cursor = 0;
    const auto* prop = w.linker().find_class("Engine.KActor");
    while (auto* actor = prop ? w.next_actor_of_class(prop, &cursor) : nullptr)
        if (w.get_byte(actor, "Physics") == 10) sleepers.push_back({actor, nullptr, w.get_vec(actor, "Location")});
    for (auto& m : moved_) {
        const auto* solid = mover(w, m.actor);
        if (!solid) continue;
        const float reach = solid->body.reach;
        const Vec3 half{reach * kUnits, reach * kUnits, reach * kUnits}, middle = mul(solid->body.position, kUnits);
        auto* component = w.get_object(m.actor, "StaticMeshComponent");
        m.middle = solid->body.position;
        m.half = {reach, reach, reach};
        for (auto& s : sleepers) {
            const Vec3 d = sub(s.at, middle);
            if (std::fabs(d.x) > half.x + kPropReach || std::fabs(d.y) > half.y + kPropReach || std::fabs(d.z) > half.z + kPropReach) continue;
            if (!s.component) s.component = w.get_object(s.actor, "StaticMeshComponent");
            if (!s.component || !w.get_bool(s.component, "BlockRigidBody") || !channels_agree(w, s.component, component)) continue;
            const bool had = find(s.component);
            const auto* body = of(w, s.component, s.actor);
            if (!body || !body->asleep) continue;
            const auto met = [&](const Body::Shape& one) {
                MeShapeContact found[kMeShapeContacts];
                return std::any_of(solid->body.shapes.begin(), solid->body.shapes.end(), [&](const Body::Shape& other) { return me_shape_contacts(shape_at(*body, one), shape_at(solid->body, other), found) > 0; });
            };
            if (std::any_of(body->shapes.begin(), body->shapes.end(), met)) wake(s.component);
            else if (!had) leave(s.component);
        }
    }
}

// Puts a body in the group of this tick.
void MeRigidBodies::join(World& w, Object* component, Entry& entry) {
    if (members_ == group_.size()) group_.push_back(std::make_unique<Member>());
    auto& m = *group_[members_++];
    m.component = component;
    m.entry = &entry;
    m.gravity = actor_gravity_z(w, entry.actor) / kUnits;
    m.collides = w.get_bool(component, "BlockRigidBody");
    m.channels = channels_of(w, component);
    m.struck = false;
    m.touches.clear();
    m.planes.clear();
    m.filter = blocking_volume_trace_filter(entry.actor, 0x86);
    m.work.pushed = m.work.twisted = {};
    entry.stepped = tick_;
}

// The body, and all that it can reach in this tick, and what those that are awake can reach.
void MeRigidBodies::gather(World& w, Object* component, Entry& entry, float dt) {
    members_ = 0;
    join(w, component, entry);
    if (loose_old || !group_[0]->collides) return;
    for (size_t i = 0; i < members_; ++i) {
        const Entry& from = *group_[i]->entry;
        if (from.body.asleep) continue;
        auto& found = found_;
        found.clear();
        for (auto& [part, other] : bodies_) {
            if (other.stepped == tick_ || !w.is_live(other.actor)) continue;
            const Vec3 d = sub(other.body.position, from.body.position);
            const float far = other.body.reach + from.body.reach + (length(from.body.velocity) + length(other.body.velocity)) * dt;
            if (dot(d, d) > far * far || w.get_byte(other.actor, "Physics") != 10 || !w.get_bool(part, "BlockRigidBody") ||
                !channels_agree(w, group_[i]->component, part)) continue;
            found.emplace_back(other.body.made, part);
        }
        std::sort(found.begin(), found.end());  // the order of the map is not the same on every machine
        for (const auto& one : found) {
            auto& other = bodies_.find(one.second)->second;
            if (other.before_scene && !other.body.asleep) write(w, one.second, other);
            join(w, one.second, other);
        }
    }
    if (members_ < 2 && !near_) return;
    // The walls of a body are not the other bodies, and not the movers: those meet it shape against shape.
    auto& loose = apart_;
    loose.clear();
    for (size_t i = 0; i < members_; ++i) loose.push_back(group_[i]->entry->actor);
    for (size_t i = 0; i < near_; ++i) loose.push_back(walls_[i]->entry->actor);
    for (size_t i = 0; i < members_; ++i)
        group_[i]->filter = [&loose, world = blocking_volume_trace_filter(group_[i]->entry->actor, 0x86)](const Object* o) {
            return std::find(loose.begin(), loose.end(), o) == loose.end() && world(o);
        };
}

void MeRigidBodies::meet(Member& one, Member& other, float h) {
    auto &a = one.entry->body, &b = other.entry->body;
    if (a.asleep && b.asleep) return;
    const Vec3 between = sub(a.position, b.position);
    if (dot(between, between) > (a.reach + b.reach) * (a.reach + b.reach)) return;
    for (const auto& s : a.shapes) {
        const auto first = shape_at(a, s);
        for (const auto& t : b.shapes) {
            ++pair_tests_;
            MeShapeContact found[kMeShapeContacts];
            const int count = me_shape_contacts(first, shape_at(b, t), found);
            for (int i = 0; i < count; ++i) {
                Pair p;
                p.one = &one;
                p.other = &other;
                p.at = found[i].at;
                p.normal = found[i].normal;
                p.arm = sub(p.at, a.position);
                p.other_arm = sub(p.at, b.position);
                // The library takes the mean of two materials unless it is told another way (documentation, not read).
                p.friction = .5f * (a.friction + b.friction);
                const Vec3 given = sub(add(one.work.pushed, cross(one.work.twisted, p.arm)), add(other.work.pushed, cross(other.work.twisted, p.other_arm)));
                const float arriving = dot(add(sub(b.speed_at(p.other_arm), a.speed_at(p.arm)), given), p.normal);
                if (arriving > kSlowestBounce) p.target = .5f * (a.restitution + b.restitution) * arriving;
                // Both skins may overlap. What is deeper is pushed apart with a speed, and the two keep it.
                p.target = std::max(p.target, kPushApart * (found[i].depth - 2.f * kSkin) / h);
                pairs_.push_back(p);
                one.work.held = other.work.held = true;
            }
        }
    }
}

void MeRigidBodies::pass(Pair& p) {
    auto &a = p.one->entry->body, &b = p.other->entry->body;
    const float light_a = 1.f / a.mass, light_b = 1.f / b.mass;
    const auto push = [&](Vec3 impulse) {
        a.velocity = add(a.velocity, mul(impulse, light_a));
        a.angular = add(a.angular, mul(a.turn(cross(p.arm, impulse)), light_a));
        b.velocity = sub(b.velocity, mul(impulse, light_b));
        b.angular = sub(b.angular, mul(b.turn(cross(p.other_arm, impulse)), light_b));
    };
    const auto weight = [&](Vec3 way) {
        return light_a * (1.f + dot(cross(a.turn(cross(p.arm, way)), p.arm), way)) + light_b * (1.f + dot(cross(b.turn(cross(p.other_arm, way)), p.other_arm), way));
    };
    const auto apart = [&] { return sub(a.speed_at(p.arm), b.speed_at(p.other_arm)); };
    const float pushed = std::max(0.f, p.pushed + (p.target - dot(apart(), p.normal)) / weight(p.normal));
    push(mul(p.normal, pushed - p.pushed));
    p.pushed = pushed;
    const Vec3 slip = apart(), along = sub(slip, mul(p.normal, dot(slip, p.normal)));
    const float fast = length(along);
    if (fast < 1.e-6f) return;
    const Vec3 way = mul(along, 1.f / fast);
    Vec3 rubbed = sub(p.rubbed, mul(way, fast / weight(way)));
    const float most = p.friction * p.pushed, much = length(rubbed);
    if (much > most) rubbed = mul(rubbed, most / much);
    push(sub(rubbed, p.rubbed));
    p.rubbed = rubbed;
}

// A part stays at the pose of the figure throughout the loose steps of a tick. Keep the
// contact point, not the figure: a script can remove the latter when it hears the impact.
struct MeRigidBodies::FigureContact {
    Object* component;
    uint64_t made;
    Body::Plane plane;
    Vec3 arm;
    MeContactInfo info;
    float target;
    bool resting;
    float impulse = 0;
};

// SetRBCollidesWithChannel (0x00d46630) applies the new mask to every shape (0x00d46560).
// Read it here, after the scripts, so FullBodyRagdoll and later changes take effect together.
// The joints step with the pose. Exchange impulses with the loose scene once before it steps.
void MeRigidBodies::meet_figures(World& w, float dt, std::vector<FigureContact>& contacts) {
    about_.clear();
    struct Figure { Object* mesh; MeRagdoll* parts; Vec3 center; float reach; };
    std::vector<Figure> figures;
    size_t cursor = 0;
    while (auto* pawn = w.next_actor_of_class(w.pawn_class(), &cursor)) {
        auto* mesh = w.is_live(pawn) ? w.get_object(pawn, w.prop_of(pawn, "Mesh3p") ? "Mesh3p" : "Mesh") : nullptr;
        auto* figure = mesh && w.find_animtree_runtime(mesh) ? animtree_runtime(w, mesh)->ragdoll() : nullptr;
        if (!figure || !w.get_bool(mesh, "BlockRigidBody")) continue;
        if (!figure->body_count() || (figure->asleep() && awake_.empty())) continue;
        // Bound the current pose once, including limbs that have moved away from the hips.
        const Vec3 center = figure->bodies_.front().position;
        float reach = 0;
        for (const auto& b : figure->bodies_) {
            const float distance = length(sub(b.position, center));
            for (const auto& s : b.shapes)
                reach = std::max(reach, distance + length(s.center) + s.radius + length(add(add(s.x, s.y), s.z)));
        }
        const Vec3 at = add(figure->origin_, center);
        figures.push_back({mesh, figure, mul(at, 1.f / kUnits), reach / kUnits});
        if (!figure->asleep()) about_.push_back({at, kPropReach + reach});
    }
    if (about_.empty() && awake_.empty()) return;
    know_actors(w);
    near_props(w, dt);
    if (figures.empty()) return;
    found_.clear();
    for (const auto& [part, e] : bodies_)
        if (w.is_live(e.actor) && w.get_byte(e.actor, "Physics") == 10 && w.get_bool(part, "BlockRigidBody"))
            found_.emplace_back(e.body.made, part);
    std::sort(found_.begin(), found_.end());
    while (group_.size() < 2) group_.push_back(std::make_unique<Member>());
    auto& one = *group_[0];
    auto& other = *group_[1];
    Entry proxy;
    other.entry = &proxy;
    other.work.pushed = other.work.twisted = {};
    auto& shape = proxy.body;
    const auto metres = [](Vec3 v) { return mul(v, 1.f / kUnits); };
    for (auto [mesh, figure, center, reach] : figures) for (const auto& candidate : found_) {
        auto* part = candidate.second;
        auto& e = bodies_.at(part);
        const Vec3 d = sub(e.body.position, center);
        const float far = reach + e.body.reach;
        if ((e.body.asleep && figure->asleep()) || dot(d, d) > far * far || !channels_agree(w, mesh, part)) continue;
        one.entry = &e;
        one.work.pushed = e.body.pushed;
        one.work.twisted = e.body.twisted;
        for (size_t index = 0; index < figure->body_count(); ++index) {
            auto& b = figure->bodies_[index];
            shape.position = metres(add(figure->origin_, b.position));
            shape.rotation = b.rotation;
            shape.velocity = figure->asleep() ? Vec3{} : metres(b.velocity);
            shape.angular = figure->asleep() ? Vec3{} : b.angular;
            shape.mass = figure->body_mass(index);
            shape.friction = b.friction;
            shape.restitution = b.restitution;
            shape.inertia[0] = shape.inertia[4] = shape.inertia[8] = kUnits * kUnits * b.inverse_inertia / b.inverse_mass;
            shape.shapes.clear();
            shape.reach = 0;
            for (const auto& s : b.shapes) {
                shape.shapes.push_back({metres(s.center), metres(s.x), metres(s.y), metres(s.z), s.radius / kUnits});
                shape.reach = std::max(shape.reach, (length(s.center) + s.radius + length(add(add(s.x, s.y), s.z))) / kUnits);
            }
            pairs_.clear();
            meet(one, other, std::min(dt, kStep));
            if (pairs_.empty()) continue;
            // Only a closing speed above the loose body's sleep energy can restart the
            // figure's rest clock. Gravity and separation of the skins are not impacts.
            bool impact = false;
            const size_t first = contacts.size();
            for (const auto& p : pairs_) {
                const Vec3 a = e.body.speed_at(p.arm), v = shape.speed_at(p.other_arm);
                const float closing = dot(sub(v, a), p.normal);
                impact |= closing > 0 && .5f * closing * closing > e.body.sleep_energy;
                // The normal points to the loose body. When it lies underneath, the
                // joint solver must hold the part, not force the box through the floor.
                // The contact is halfway between surfaces. Leave the two skins overlapped.
                if (-p.normal.z > b.prop.normal.z) {
                    const Vec3 at = sub(mul(p.at, kUnits), figure->origin_);
                    b.prop = {mul(p.normal, -1), add(at, mul(p.normal, 2 * kSkin * kUnits)), mul(a, kUnits)};
                }
                contacts.push_back({part, e.body.made, {p.at, p.normal, nullptr, kSkin, mesh->outer, mesh, 0, v}, p.arm,
                                    {mul(p.at, kUnits), p.normal, {mul(a, kUnits), mul(v, kUnits)}}, p.target, figure->asleep()});
            }
            if (!impact) continue;
            const Vec3 velocity = e.body.velocity, angular = e.body.angular;
            for (int i = 0; i < kPasses; ++i) for (auto& p : pairs_) pass(p);
            bool pushed = false;
            for (size_t i = 0; i < pairs_.size(); ++i) {
                const auto& p = pairs_[i];
                auto& c = contacts[first + i];
                c.plane.speed = shape.speed_at(p.other_arm);
                c.impulse = p.pushed;
                c.resting = false;
                pushed |= p.pushed > .01f * std::min(dt, kStep);
            }
            if (!pushed) {
                e.body.velocity = velocity;
                e.body.angular = angular;
                continue;
            }
            if (e.body.asleep) wake(part);
            figure->wake();
            b.velocity = mul(shape.velocity, kUnits);
            b.angular = shape.angular;
        }
    }
    other.entry = nullptr;
    pairs_.clear();
}

// One step of the scene for the bodies of the group. A body alone takes the same path with no pair.
void MeRigidBodies::step_group(float h, std::vector<FigureContact>& contacts) {
    pairs_.clear();
    const auto start = [&](Member& m) {
        m.work.count = 0;
        m.work.correction = {};
        m.work.held = false;
        look(m, h);
        auto& body = m.entry->body;
        body.begin(m.gravity, h, m.planes, m.work);
        // Keep the part as a moving support through the gravity steps. Body::end
        // accumulates its normal impulse on the plane, just as for the level.
        for (auto& c : contacts) {
            if (c.component != m.component || c.made != body.made || c.plane.normal.z < 0) continue;
            if (m.work.count == Body::Work::kContacts) break;
            auto& p = c.plane;
            if (dot(sub(add(body.position, c.arm), p.at), p.normal) >= p.skin) continue;
            // A pickup must follow a moving support until the figure itself settles.
            if (!c.resting && p.normal.z > 0) body.quiet = 0;
            m.work.contacts[m.work.count++] = {c.arm, p.normal, c.target, 0, {}, p.speed, &p};
        }
    };
    for (size_t i = 0; i < members_; ++i)
        if (!group_[i]->entry->body.asleep) start(*group_[i]);
    for (size_t i = 0; i < members_; ++i)
        for (size_t k = i + 1; k < members_; ++k) {
            const size_t before = pairs_.size();
            meet(*group_[i], *group_[k], h);
            if (pairs_.size() == before) continue;
            for (auto* m : {group_[i].get(), group_[k].get()}) {
                if (!m->entry->body.asleep) continue;
                // It was still: it wakes, and falls from this step on.
                wake(m->component);
                start(*m);
                m->work.held = true;
            }
        }
    for (size_t i = 0; i < members_; ++i)
        for (size_t k = 0; k < near_; ++k)
            if (group_[i]->entry->prop && !group_[i]->entry->body.asleep && group_[i]->collides && group_[i]->channels.agree(walls_[k]->channels)) meet(*group_[i], *walls_[k], h);
    for (int i = 0; i < kPasses; ++i) {
        for (size_t k = 0; k < members_; ++k) {
            auto& m = *group_[k];
            if (!m.entry->body.asleep && (!i || m.work.count > 1 || m.work.held)) m.entry->body.pass(m.work);
        }
        for (auto& p : pairs_) pass(p);
    }
    for (size_t i = 0; i < members_; ++i)
        if (!group_[i]->entry->body.asleep) group_[i]->entry->body.end(h, group_[i]->work);
    // Those that touch sleep together.
    for (bool changed = true; changed;) {
        changed = false;
        for (const auto& p : pairs_) {
            if (p.other->entry->fixed) continue;
            float &a = p.one->entry->body.quiet, &b = p.other->entry->body.quiet;
            if ((a >= kWakeSeconds) == (b >= kWakeSeconds)) continue;
            a = std::min(a, b);
            b = a;
            changed = true;
        }
    }
    for (size_t i = 0; i < members_; ++i) {
        auto& m = *group_[i];
        auto& body = m.entry->body;
        if (body.asleep) continue;
        if (body.quiet >= kWakeSeconds) body.rest();
        m.struck |= body.struck;
        // One call for each two that push each other, in each step (0x00f8d5c0).
        const size_t first = m.touches.size();
        const auto told = [&](const Object* actor, const Object* component) {
            return std::any_of(m.touches.begin() + std::ptrdiff_t(first), m.touches.end(), [&](const Touch& t) { return t.component == component && t.actor == actor; });
        };
        for (const auto& p : m.planes)
            if (p.pushed * body.mass > .01f * h && !told(p.actor, p.component))
                m.touches.push_back({p.actor, p.component, mul(p.at, kUnits), p.normal, p.arm ? *p.arm : sub(p.at, body.position), {}});
        for (const auto& p : pairs_) {
            const bool one = p.one == &m;
            if ((!one && p.other != &m) || !(p.pushed > .01f * h)) continue;
            const auto& other = one ? *p.other : *p.one;
            if (!told(other.entry->actor, other.component))
                m.touches.push_back({other.entry->actor, other.component, mul(p.at, kUnits), one ? p.normal : mul(p.normal, -1.f), one ? p.arm : p.other_arm, one ? p.other_arm : p.arm});
        }
    }
}

// What 0x00d45220 does with each body in the box of a field. The place goes in in world units, but the speed in metres a second
// and the answer is a force in newtons: the PC converts neither (0x00f8c9a0, 0x00f8c4f0).
void MeRigidBodies::drive(World& w, const std::vector<MeForceField>& fields) {
    if (loose_old) return;
    if (driven_) for (auto& [component, entry] : bodies_) entry.body.driven = entry.body.turned = {};
    driven_ = false;
    const bool some = std::any_of(fields.begin(), fields.end(), [](const MeForceField& f) { return f.bodies; });
    if (some || figures_driven_) {
        figures_driven_ = false;
        size_t cursor = 0;
        while (auto* pawn = w.next_actor_of_class(w.pawn_class(), &cursor)) {
            auto* mesh = w.is_live(pawn) ? w.get_object(pawn, w.prop_of(pawn, "Mesh3p") ? "Mesh3p" : "Mesh") : nullptr;
            auto* parts = mesh && w.find_animtree_runtime(mesh) ? animtree_runtime(w, mesh)->ragdoll() : nullptr;
            if (!parts) continue;
            static const std::vector<MeForceField> none;
            const bool takes = w.get_bool(pawn, "bCollideActors") && w.get_bool(mesh, "CollideActors") && !w.get_bool(mesh, "bIgnoreForceField");
            figures_driven_ |= parts->drive(takes ? fields : none, w.get_byte(mesh, "RBChannel"), w.get_bool(mesh, "bIgnoreRadialForce"));
        }
    }
    if (!some) return;
    // A prop has its body from the start on the PC. Ours gets it when the field first reaches it.
    size_t cursor = 0;
    const auto* prop = w.linker().find_class("Engine.KActor");
    while (auto* actor = prop ? w.next_actor_of_class(prop, &cursor) : nullptr) {
        auto* component = w.get_object(actor, "StaticMeshComponent");
        if (!component || find(component) || w.get_byte(actor, "Physics") != 10) continue;
        const Vec3 at = w.get_vec(actor, "Location");
        const auto near = [&](const MeForceField& f) {
            // The middle can be away from the place of the actor, never by more than this: 468 units at most in the 641 packages.
            constexpr float kFar = 500;
            return f.bodies && at.x > f.low.x - kFar && at.y > f.low.y - kFar && at.z > f.low.z - kFar && at.x < f.high.x + kFar && at.y < f.high.y + kFar && at.z < f.high.z + kFar;
        };
        if (std::any_of(fields.begin(), fields.end(), near)) of(w, component, actor);
    }
    woken_.clear();
    for (const auto& field : fields) {
        if (!field.bodies) continue;
        for (auto& [component, entry] : bodies_) {
            const auto channel = w.get_byte(component, "RBChannel");
            if (channel == 1 || channel > 12 || !(field.channels >> channel & 1) || !w.is_live(entry.actor) || !w.get_bool(entry.actor, "bCollideActors") ||
                !w.get_bool(component, "CollideActors") || w.get_bool(component, "bIgnoreForceField") ||
                (field.round && w.get_bool(component, "bIgnoreRadialForce"))) continue;
            auto& body = entry.body;
            Vec3 force;
            if (!field.push(mul(body.position, kUnits), body.velocity, &force)) continue;
            body.driven = add(body.driven, mul(force, 1.f / body.mass));
            if (field.torque != 0) body.turned = add(body.turned, mul(body.turn({0, 0, field.torque}), 1.f / body.mass));
            driven_ = true;
            woken_.emplace_back(entry.body.made, component);
        }
    }
    std::sort(woken_.begin(), woken_.end());
    for (const auto& one : woken_) wake(one.second);
}

void (*MeRigidBodies::log)(const char* line) = nullptr;

void MeRigidBodies::step(World& w, float dt) {
    if (!log || (awake_.empty() && moved_.empty())) return step_all(w, dt);
    const uint64_t start = perf::bench_now();
    step_all(w, dt);
    const uint64_t ns = perf::bench_now() - start;
    auto& c = cost_;
    const bool nobody = awake_.empty();
    if (nobody && !c.ticks) return;  // movers alone woke nobody
    ++c.ticks;
    c.awake += awake_.size();
    c.most_awake = std::max<uint64_t>(c.most_awake, awake_.size());
    c.rays += rays_;
    c.tests += pair_tests_;
    c.ns += ns;
    c.most_ns = std::max(c.most_ns, ns);
    if (c.ticks < 60 && !nobody) return;
    char line[160];
    std::snprintf(line, sizeof line, "loose bodies: ticks=%u awake=%.1f most=%u rays=%.0f shape_tests=%.0f us=%.0f most_us=%.0f", c.ticks, double(c.awake) / c.ticks,
                  unsigned(c.most_awake), double(c.rays) / c.ticks, double(c.tests) / c.ticks, double(c.ns) / c.ticks / 1000, double(c.most_ns) / 1000);
    log(line);
    c = {};
}

void MeRigidBodies::step_all(World& w, float dt) {
    rays_ = pair_tests_ = 0;
    if (!(dt > 0)) return;
    tick_seconds_ = dt;
    if (!moved_.empty()) wake_by_movers(w);
    std::vector<FigureContact> contacts;
    if (!loose_old) meet_figures(w, dt, contacts);
    if (awake_.empty()) {
        known_ = 0;
        return moved_.clear();
    }
    dt = std::min(dt, .3333f);
    const int steps = std::clamp(int(std::ceil(dt / kStep)), 1, 5);
    ++tick_;
    near_ = 0;
    if (!loose_old) near_movers(w, dt);
    order_ = awake_;
    for (auto* component : order_) {  // the sound of a bounce can make or end a body
        const auto it = bodies_.find(component);
        if (it == bodies_.end()) continue;
        auto& entry = it->second;
        if (entry.stepped == tick_) continue;
        if (!w.is_live(entry.actor) || w.get_byte(entry.actor, "Physics") != 10) {
            bodies_.erase(it);
            continue;
        }
        if (entry.before_scene || entry.body.asleep) write(w, component, entry);
        if (entry.body.asleep) {
            if (entry.prop && !loose_old) me_prop_tick(w, entry.actor);
            continue;
        }
        gather(w, component, entry, dt);
        const auto awake = [&](const auto& m) { return !m->entry->body.asleep; };
        for (int i = 0; i < steps && std::any_of(group_.begin(), group_.begin() + std::ptrdiff_t(members_), awake); ++i) step_group(dt / steps, contacts);
        size_t told = 0;
        for (size_t i = 0; i < members_; ++i) {
            auto& m = *group_[i];
            if (!m.entry->listed) continue;  // nothing woke it
            m.entry->moving = true;
            if (!m.entry->before_scene) write(w, m.component, *m.entry);
            if (!w.get_bool(m.component, "bNotifyRigidBodyCollision")) m.touches.clear();
            if (told == told_.size()) told_.emplace_back();
            auto& one = told_[told++];
            one.component = m.component;
            one.struck = m.struck;
            one.touches.assign(m.touches.begin(), m.touches.end());
        }
        // From here on a script that hears a touch can start or end a body.
        for (size_t i = 0; i < told; ++i) {
            const auto& one = told_[i];
            if (!loose_old) {
                // As with the level, one report per other component. The weapon is
                // side 0 and the policeman side 1, with their speeds before the push.
                for (auto it = contacts.begin(); it != contacts.end(); ++it) {
                    const auto& c = *it;
                    if (c.component != one.component) continue;
                    const auto* body = find(one.component);
                    if (!body || body->made != c.made || !w.get_bool(one.component, "bNotifyRigidBodyCollision")) break;
                    const auto heard = [&](const FigureContact& hit) {
                        return hit.component == c.component && hit.plane.component == c.plane.component &&
                               hit.impulse + hit.plane.pushed * body->mass > .01f * dt / steps;
                    };
                    if (!heard(c) || std::any_of(contacts.begin(), it, heard) || !w.is_live(c.plane.actor)) continue;
                    report(w, one.component, {c.plane.actor, c.plane.component, c.info.at, c.info.normal, c.arm}, &c.info);
                }
                for (const auto& touch : one.touches) report(w, one.component, touch);
            } else if (const auto kept = bodies_.find(one.component); one.struck && kept != bodies_.end() && w.get_bool(one.component, "bNotifyRigidBodyCollision")) {
                w.event(kept->second.actor, "RigidBodyCollision");
            }
        }
        if (loose_old) continue;
        // The actor reads the speed after the contacts were told.
        for (size_t i = 0; i < told; ++i)
            if (const auto kept = bodies_.find(told_[i].component); kept != bodies_.end()) {
                kept->second.before = kept->second.last;
                kept->second.last = mul(kept->second.body.velocity, kUnits);
                if (kept->second.prop) me_prop_tick(w, kept->second.actor);
            }
    }
    const auto rests = [&](Object* component) {
        const auto it = bodies_.find(component);
        if (it == bodies_.end()) return true;
        auto& entry = it->second;
        entry.listed = !entry.body.asleep || entry.moving || (entry.prop && w.get_bool(entry.actor, "bSlideActive"));
        if (!entry.listed) entry.body.still = next_number();
        return !entry.listed;
    };
    awake_.erase(std::remove_if(awake_.begin(), awake_.end(), rests), awake_.end());
    moved_.clear();
}

// 0x00ea6840, called for each contact after the scene (0x00ac1b00). The level does not move, so its speed is zero.
// HitComponent, then OtherComponent (0x00ea6840).
void me_tell_components(const Function* event, uint8_t* parms, const Object* mine, const Object* other, const MeContactInfo* info) {
    const Object* parts[] = {mine, other};
    size_t next = 0;
    for (auto* p : event->own_props)
        if ((p->prop_flags & CPF_Parm) && (p->pk == PropKind::Component || p->pk == PropKind::Object) && next < 2) std::memcpy(parms + p->offset, &parts[next++], sizeof(Object*));
    if (!info) return;
    // RigidCollisionData.ContactInfos, one element (0x00f8d5c0).
    for (auto* p : event->own_props) {
        const auto* list = (p->prop_flags & CPF_Parm) && p->pk == PropKind::Struct ? apt::find_property(prop_struct_type(p), "ContactInfos") : nullptr;
        const auto* one = list && list->pk == PropKind::Array ? prop_inner(list) : nullptr;
        if (!one || one->pk != PropKind::Struct) continue;
        auto& array = *reinterpret_cast<ScriptArray*>(parms + p->offset + list->offset);
        array_resize(array, 1, prop_element_stride(one));
        const auto put = [&](const char* name, const void* value, size_t size) {
            const auto* field = apt::find_property(prop_struct_type(one), name);
            if (field && size_t(field->size()) == size) std::memcpy(static_cast<uint8_t*>(array.data) + field->offset, value, size);
        };
        put("ContactPosition", &info->at, sizeof info->at);
        put("ContactNormal", &info->normal, sizeof info->normal);
        put("ContactVelocity", info->speeds, sizeof info->speeds);
        return;
    }
}

// The figure is the first side and the ground the second, as measured on the PC. Dying.RigidBodyCollision of the policeman reads the
// second, which does not move, so his fall makes no sound: a fault of the game that we keep. How hard the two close goes by the speed that the body of the first bone kept, for each part (0x00ea6840 with GetRootBodyInstance).
void me_tell_fallen(World& w, Object* actor, Object* component, const MeRagdoll& figure) {
    const Vec3 kept = figure.kept_speed();
    const auto hears = [&](const MeRagdoll::Touch& touch) {
        return me_script_hears(w.get_float(component, "ScriptRigidBodyCollisionThreshold"), me_closing_speed(me_contact_speed(kept, touch.speed), {}, touch.normal));
    };
    if (std::none_of(figure.touches().begin(), figure.touches().end(), hears)) return;
    const auto touches = figure.touches();  // a script can end the figure
    for (const auto& touch : touches) {
        if (!w.is_live(actor) || !w.get_bool(component, "bNotifyRigidBodyCollision")) return;
        if (!hears(touch)) continue;
        const MeContactInfo info{touch.at, touch.normal, {touch.speed, {}}};
        w.event_parms(actor, "RigidBodyCollision", [&](Function* fn, uint8_t* parms) { me_tell_components(fn, parms, component, nullptr, &info); });
    }
}

void MeRigidBodies::report(World& w, Object* component, const Touch& touch, const MeContactInfo* info) {
    const auto it = bodies_.find(component);
    if (it == bodies_.end()) return;
    auto* actor = it->second.actor;
    const auto& body = it->second.body;
    const Vec3 speed = me_contact_speed(it->second.before, info ? info->speeds[0] : mul(body.speed_at(touch.arm), kUnits));
    Vec3 other = info ? info->speeds[1] : Vec3{}, spin = body.angular;
    if (const auto met = bodies_.find(touch.component); met != bodies_.end()) {
        const auto& b = met->second.body;
        other = me_contact_speed(met->second.before, mul(b.speed_at(touch.other_arm), kUnits));
        spin = sub(spin, b.angular);
    }
    const float closing = me_closing_speed(speed, other, touch.normal);
    if (me_script_hears(w.get_float(component, "ScriptRigidBodyCollisionThreshold"), closing))
        w.event_parms(actor, "RigidBodyCollision", [&](Function* fn, uint8_t* parms) { me_tell_components(fn, parms, component, touch.component, info); });
    if (!w.is_live(actor)) return;
    if (auto* kismet = w.kismet()) kismet->notify_rigid_collision(actor, touch.actor, closing, touch.at);
    const auto* prop = w.linker().find_class("Engine.KActor");
    if (w.is_live(actor) && prop && actor->is_a(prop))
        me_prop_heard(w, actor, me_prop_contact(sub(other, speed), mul(spin, -1.f), touch.normal), touch.at, touch.normal, true);
}

void MeRigidBodies::write(World& w, Object* component, Entry& entry) {
    if (!entry.moving) return;
    auto& body = entry.body;
    auto* actor = entry.actor;
    w.set_vec(actor, "Velocity", mul(body.velocity, kUnits));
    w.set_vec(actor, "AngularVelocity", body.angular);
    const Vec3 at = mul(body.bone(), kUnits), was = w.get_vec(actor, "Location"), d = sub(at, was);
    if (dot(d, d) > .0001f) w.set_vec(actor, "Location", at);
    if (entry.prop) {
        w.set_rot(actor, "Rotation", rot_from_quat(body.rotation));
        entry.moving = !body.asleep;
        return;
    }
    // The actor keeps its rotation, the mesh shows the one of the body.
    w.set_rot(component, "Rotation", rot_from_quat(quat_mul(inverse(quat_from_rot(w.get_rot(actor, "Rotation"))),
                                                          quat_mul(body.rotation, inverse(entry.drawn)))));
    entry.moving = !body.asleep;
}

Vec3 me_contact_speed(Vec3 kept, Vec3 point) { return kept.x == 0.f && kept.y == 0.f && kept.z == 0.f ? point : kept; }

float me_closing_speed(Vec3 one, Vec3 other, Vec3 n) {
    // The PC keeps the whole sum in its wide registers.
    const double x = double(other.x) - one.x, y = double(other.y) - one.y, z = double(other.z) - one.z;
    return float(std::fabs(z * n.z + n.y * y + n.x * x));
}

MePropContact me_prop_contact(Vec3 apart, Vec3 spin, Vec3 n) {
    const float along = n.y * apart.y + n.z * apart.z + n.x * apart.x;
    const Vec3 slip{apart.x - n.x * along, apart.y - n.y * along, apart.z - n.z * along};
    const double turns = std::sqrt(double(spin.x * spin.x + spin.y * spin.y + spin.z * spin.z)) * 70.;
    MePropContact out;
    out.slides = float(std::sqrt(double(slip.x * slip.x + slip.y * slip.y + slip.z * slip.z)));
    out.hard = std::fabs(along);
    if (turns > double(out.hard)) out.hard = float(turns);
    return out;
}

Object* me_prop_material(World& w, Object* prop) {
    auto* component = w.get_object(prop, "StaticMeshComponent");
    if (auto* own = w.get_object(component, "PhysMaterialOverride")) return own;
    if (auto* mesh = w.get_object(component, "StaticMesh"))
        if (auto* setup = w.linker().find_export_child(mesh, names().make("RB_BodySetup")))
            return w.get_object(setup, "PhysMaterial");
    return nullptr;
}

void me_prop_heard(World& w, Object* prop, MePropContact contact, Vec3 at, Vec3 normal, bool one) {
    auto* material = me_prop_material(w, prop);
    const float now = float(w.time());
    const auto limit = [&](const char* name) { return material ? w.get_float(material, name) : 0.f; };
    const auto tell = [&](Object* part, const char* what, float value) {
        w.event_parms(part, "SetFloatParameter", [&](Function* fn, uint8_t* parms) {
            const Name name = names().make(what);
            for (auto* p : fn->own_props) {
                if (!(p->prop_flags & CPF_Parm)) continue;
                if (p->pk == PropKind::Name) std::memcpy(parms + p->offset, &name, sizeof name);
                if (p->pk == PropKind::Float) std::memcpy(parms + p->offset, &value, sizeof value);
            }
        });
    };
    const auto put = [&](Object* part) {  // the part hangs on the prop
        const Quat back = inverse(quat_from_rot(w.get_rot(prop, "Rotation")));
        Vec3 way = quat_rotate(back, normal);
        if (!one) way = mul(way, -1.f);
        w.set_vec(part, "Translation", quat_rotate(back, sub(at, w.get_vec(prop, "Location"))));
        w.set_rot(part, "Rotation", me_vector_rotation(way));
    };
    const bool sliding = w.get_bool(prop, "bSlideActive");
    const bool hits = contact.hard > limit("ImpactThreshold") && now - w.get_float(prop, "LastImpactTime") > limit("ImpactReFireDelay") && !sliding;
    if (hits) {
        if (auto* sparks = w.get_object(prop, "ImpactEffectComponent")) {
            put(sparks);
            tell(sparks, "ImpactVel", contact.hard);
            w.event(sparks, "ActivateSystem");
        }
        auto *first = w.get_object(prop, "ImpactSoundComponent"), *second = w.get_object(prop, "ImpactSoundComponent2");
        if (first && second) {  // one still rings when the next hit comes
            bool alone = true;
            bool& turn = w.vm().me_state ? w.vm().me_state->rigid_bodies.first_sound : alone;  // one for all props, as on the PC (0x01f67254)
            auto* sound = turn ? first : second;
            turn = !turn;
            tell(sound, "ImpactVel", contact.hard);
            w.event(sound, "Play");
        }
        w.set_float(prop, "LastImpactTime", now);
    }
    // While it slides no hit is heard. The slide ends in the first tick without one, see MeRigidBodies::step.
    const bool slides = contact.slides > limit("SlideThreshold");
    w.set_bool(prop, "bCurrentSlide", slides);
    if (!sliding && slides && now - w.get_float(prop, "LastSlideTime") > limit("SlideReFireDelay") && !hits) {
        for (const char* name : {"SlideEffectComponent", "SlideSoundComponent"})
            if (auto* part = w.get_object(prop, name)) {
                tell(part, "SlideVel", contact.slides);
                if (name[5] == 'E') w.event(part, "ActivateSystem");
                else w.event_parms(part, "FadeIn", [](Function* fn, uint8_t* parms) {
                    float values[] = {.5f, 1.f};
                    size_t next = 0;
                    for (auto* p : fn->own_props)
                        if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Float && next < 2) std::memcpy(parms + p->offset, &values[next++], sizeof(float));
                });
            }
        w.set_bool(prop, "bSlideActive", true);
    }
    if (!w.get_bool(prop, "bSlideActive")) return;
    if (auto* sparks = w.get_object(prop, "SlideEffectComponent")) {
        tell(sparks, "SlideVel", contact.slides);
        put(sparks);
    }
    if (auto* sound = w.get_object(prop, "SlideSoundComponent")) tell(sound, "SlideVel", contact.slides);
}

// The slide of a KActor in its own tick, 0x00ea44c0: without one since the last tick its sound fades.
void me_prop_tick(World& w, Object* prop) {
    if (!w.get_bool(prop, "bCurrentSlide") && w.get_bool(prop, "bSlideActive")) {
        if (auto* sparks = w.get_object(prop, "SlideEffectComponent")) w.event(sparks, "DeactivateSystem");
        if (auto* sound = w.get_object(prop, "SlideSoundComponent"))
            w.event_parms(sound, "FadeOut", [](Function* fn, uint8_t* parms) {
                const float seconds = .4f;
                for (auto* p : fn->own_props)
                    if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Float) {
                        std::memcpy(parms + p->offset, &seconds, sizeof seconds);
                        return;
                    }
            });
        w.set_float(prop, "LastSlideTime", float(w.time()));
        w.set_bool(prop, "bSlideActive", false);
    }
    w.set_bool(prop, "bCurrentSlide", false);
}

Vec3 me_radial_impulse(Vec3 origin, float radius, float strength, bool fades, Vec3 centre) {
    // The PC keeps the differences in its wide registers for the length.
    const Vec3 from = mul(origin, .02f);
    const double x = double(centre.x) - from.x, y = double(centre.y) - from.y, z = double(centre.z) - from.z;
    const Vec3 way{float(x), float(y), float(z)};
    const float far = float(std::sqrt(z * z + y * y + x * x)), units = far * kUnits;
    if (units > radius) return {};
    const float inverse = far != 0 ? 1.f / far : 1.f;
    const float much = fades ? (1.f - units / radius) * (strength * .02f) : strength * .02f;
    return {way.x * inverse * much, way.y * inverse * much, way.z * inverse * much};
}

}  // namespace amr
