// Which body of a pawn a sweep can meet, and which actors touch. The rules are private to the file.
// The case answers the ray of the sight.
#include "core/me_trace.h"
namespace amr::me_trace {
bool ray_of_the_case(World&, Object* source, Vec3 from, Vec3 to, uint32_t flags, SweepHit& hit);
}
// The events of the level that hang on an actor. The cases of the touches write them down.
#include "core/kismet.h"
#include "core/world.h"
namespace amr {
struct LevelOfTheCase {
    void notify_touch(Object* originator, Object* instigator, bool begin);
    std::vector<Object*> touch_movers() const { return {}; }  // no level registrations in these isolated calls
};
LevelOfTheCase* level_of_the_case();
}
#define world_or_mover_ray ray_of_the_case
#define Kismet LevelOfTheCase
#define kismet() generation() ? level_of_the_case() : nullptr
// The script behind an event does not run.
#define call_with_object(object, name, argument, text) event_parms(object, text, std::function<void(Function*, uint8_t*)>{})
#include "core/actor_collision.cpp"
#undef call_with_object
#undef world_or_mover_ray
#undef Kismet
#undef kismet
#include "core/me_rigid_body.h"
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
void note_touch(Bench& b, uint32_t what, Object* who) {
    b.loose("event.trail") = b.loose("event.trail") * 8 + what * 2 + (who == b.object("other"));
}
}  // namespace
namespace amr {
void LevelOfTheCase::notify_touch(Object* originator, Object*, bool) {
    if (pcbench::current->has("has_self")) note_touch(*pcbench::current, 2, originator);
}
LevelOfTheCase* level_of_the_case() {
    static LevelOfTheCase level;
    return &level;
}
}  // namespace amr
namespace {
pcbench::Maker touches(bool begin) {
    return [begin](Bench& b) {
        actor_collision_bind(b.world.linker());
        auto *self = b.object("self"), *other = b.object("other");
        const auto count = [&b](Object* actor) {
            return reinterpret_cast<const ScriptArray*>(actor->props + b.world.prop_of(actor, "Touching")->offset)->num;
        };
        b.counted = {"Touch", "UnTouch"};
        b.heard = [&b, self, other](const std::string& name, Object* actor, const Bench::Write&) {
            if (name == "Touch" || name == "UnTouch") note_touch(b, 1, actor);
            if (name == "Touch" && b.loose("leaves")) touching_remove(actor, actor == self ? other : self);
        };
        return [&b, self, other, count, begin] {
            b.loose("event.trail") = 0;
            touching_remove(self, other);
            touching_remove(other, self);
            if (b.loose("has_self")) touching_add(self, other);
            if (b.loose("has_other")) touching_add(other, self);
            const bool paired = b.loose("has_self") && b.loose("has_other");
            tracked_volumes(b.world, self).clear();
            if (is_volume(other)) {
                if (paired) tracked_volumes(b.world, self)[other] = true;
                if (begin) volume_begin(b.world, self, other, {});
                else volume_end(b.world, self, other, true, true);
            } else if (begin) {
                touch_begin(b.world, self, other, {}, {});
            } else {
                touch_end(b.world, self, other, {}, {});
            }
            b.loose("event.has.self") = uint32_t(count(self));
            b.loose("event.has.other") = uint32_t(count(other));
        };
    };
}
ScriptArray& raw_array(const apt::Value& v) { return *reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(v.data)); }
// A box that stands in a hull. The hull is one of the convex elements of a brush, as in the game.
const pcbench::Register box_in_hull("box_in_hull", [](Bench& b) {
    struct List {
        const char* field;
        const char* count;
        std::vector<const float*> from;
        std::vector<Vec3> now;
    };
    auto lists = std::make_shared<std::vector<List>>();
    for (const auto& [name, field, count, most] : {std::tuple{"points", "VertexData", "hull+4", 32}, {"faces", "FaceNormalDirections", "hull+52", 44}, {"edges", "EdgeDirections", "hull+40", 64}}) {
        List list{field, count, {}, std::vector<Vec3>(size_t(most))};
        for (int k = 0; k < 3 * most; ++k) list.from.push_back(&b.number(std::string(name) + "+" + std::to_string(4 * k)));
        lists->push_back(std::move(list));
    }
    return [&b, lists, part = b.object("part")] {
        auto all = apt::property(part, "BrushAggGeom").field("ConvexElems");
        auto& elements = raw_array(all);
        if (!elements.num) array_resize(elements, 1, prop_element_stride(prop_inner(all.property)));
        const auto hull = all.element(0);
        for (auto& list : *lists) {
            for (size_t k = 0; k < list.now.size(); ++k) list.now[k] = {*list.from[3 * k], *list.from[3 * k + 1], *list.from[3 * k + 2]};
            auto& array = raw_array(hull.field(list.field));
            array.data = list.now.data();
            array.num = array.max = int32_t(b.loose(list.count));
        }
        const auto vector = [&](const std::string& key, int at = 0) {
            return Vec3{b.number(key + "+" + std::to_string(at)), b.number(key + "+" + std::to_string(at + 4)), b.number(key + "+" + std::to_string(at + 8))};
        };
        const Vec3 rows[3] = {vector("axes"), vector("axes", 16), vector("axes", 32)};
        HullContact out;
        const bool inside = hull_box_overlap(hull, rows, vector("extent"), vector("start"), nullptr, true, out);
        for (auto& list : *lists) {
            auto& array = raw_array(hull.field(list.field));
            array = {};
        }
        b.loose("ret") = !inside;
        if (!inside) return;
        b.number("hit+20") = out.normal.x;
        b.number("hit+24") = out.normal.y;
        b.number("hit+28") = out.normal.z;
        b.number("deep+0") = out.depth;
    };
});
// A ray at one body of a bone.
pcbench::Maker ray_at(PhysicsElement kind) {
    return [kind](Bench& b) {
        return [&b, kind] {
            const auto vector = [&](const std::string& key) {
                return Vec3{b.number(key + "+0"), b.number(key + "+4"), b.number(key + "+8")};
            };
            Mat4 frame;
            for (int n = 0; n < 16; ++n) frame.m[n] = b.number("matrix+" + std::to_string(4 * n));
            const float scale = b.number("scale");
            const auto size = [&](int n) { return b.has("elem+" + std::to_string(64 + 4 * n)) ? scale * b.number("elem+" + std::to_string(64 + 4 * n)) : 0.f; };
            CollisionHit hit{};
            const bool met = physics_element_line_check(frame, kind, {size(0), size(1), size(2)}, vector("start"), vector("end"), hit);
            b.loose("ret") = !met;
            if (!met) return;
            b.number("hit+32") = hit.time;
            b.number("hit+20") = hit.normal.x;
            b.number("hit+24") = hit.normal.y;
            b.number("hit+28") = hit.normal.z;
        };
    };
}
const pcbench::Register ray_sphere("ray_sphere", ray_at(PhysicsElement::Sphere));
const pcbench::Register ray_box("ray_box", ray_at(PhysicsElement::Box));
const pcbench::Register ray_sphyl("ray_sphyl", ray_at(PhysicsElement::Sphyl));
// The same ray at a whole body with one part of each kind, each there or not.
const pcbench::Register ray_body("ray_body", [](Bench& b) {
    return [&b, part = b.object("part"), planes = std::make_shared<std::vector<float>>(4 * 9)] {
        const auto number = [&](const char* key, int at) { return b.number(std::string(key) + "+" + std::to_string(at)); };
        const auto vector = [&](const char* key) { return Vec3{number(key, 0), number(key, 4), number(key, 8)}; };
        const auto body = apt::property(part, "BrushAggGeom");
        const auto one = [&](const char* list, int count) {
            const auto all = body.field(list);
            auto& array = raw_array(all);
            if (!array.data) array_resize(array, 1, prop_element_stride(prop_inner(all.property)));
            array.num = 1;
            const auto element = all.element(0);
            array.num = int32_t(b.loose("geom+" + std::to_string(count)));
            return element;
        };
        const auto shape = [&](const char* list, int count, const char* key, std::initializer_list<const char*> sizes) {
            const auto element = one(list, count);
            const auto matrix = element.field("TM");
            int k = 0;
            for (const char* plane : {"XPlane", "YPlane", "ZPlane", "WPlane"}) {
                const auto row = matrix.field(plane);
                for (const char* axis : {"X", "Y", "Z", "W"}) *reinterpret_cast<float*>(const_cast<uint8_t*>(row.field(axis).data)) = number(key, 4 * k++);
            }
            for (const char* size : sizes) *reinterpret_cast<float*>(const_cast<uint8_t*>(element.field(size).data)) = number(key, 4 * k++);
        };
        shape("SphereElems", 4, "ball", {"Radius"});
        shape("BoxElems", 16, "box", {"X", "Y", "Z"});
        shape("SphylElems", 28, "pill", {"Radius", "Length"});
        auto& faces = raw_array(one("ConvexElems", 40).field("FacePlaneData"));
        for (int n = 0; n < 9; ++n)
            for (int k = 0; k < 4; ++k) (*planes)[size_t(4 * n + k)] = number("planes", 16 * n + 4 * ((k + 3) % 4));  // ours keeps W first
        faces.data = planes->data();
        faces.num = faces.max = 9;
        Mat4 frame;
        for (int n = 0; n < 16; ++n) frame.m[n] = number("matrix", 4 * n);
        CollisionHit hit{};
        const bool met = aggregate_line_check(body, frame, b.number("scale"), vector("start"), vector("end"), hit);
        b.loose("ret") = !met;
        if (!met) return;
        b.number("hit+32") = hit.time;
        const float out[] = {hit.location.x, hit.location.y, hit.location.z, hit.normal.x, hit.normal.y, hit.normal.z};
        for (int k = 0; k < 6; ++k) b.number("hit+" + std::to_string(8 + 4 * k)) = out[k];
    };
});
// The volume a pawn is in, and who hears that it is another one.
const pcbench::Register pawn_zone("pawn_zone", [](Bench& b) {
    actor_collision_bind(b.world.linker());
    std::vector<Object*> all;
    for (const char* name : {"one", "two", "three"}) all.push_back(b.object(name));
    const auto number = [&b, all](Object* o) -> uint32_t {
        for (uint32_t n = 0; n < 3; ++n) if (o == all[n]) return n + 1;
        return o == b.object("plain") ? 4 : o ? 5 : 0;
    };
    b.counted = {"PawnLeavingVolume", "PhysicsVolumeChange", "NotifyPhysicsVolumeChange", "PawnEnteredVolume"};
    b.heard = [&b, number](const std::string& name, Object* actor, const Bench::Write&) {
        const uint32_t what = name == "PawnLeavingVolume" ? 1 : name == "PhysicsVolumeChange" ? 2 : name == "NotifyPhysicsVolumeChange" ? 3 : name == "PawnEnteredVolume" ? 4 : 0;
        if (what) b.loose("event.trail") = b.loose("event.trail") * 32 + what * 6 + number(actor);
    };
    return [&b, all, self = b.object("self")] {
        b.loose("event.trail") = 0;
        std::vector<Object*> touched;
        for (int n = 0; n < 3; ++n) if (b.loose("touches" + std::to_string(n))) touched.push_back(all[n]);
        set_body_volume(b.world, self, true, pick_pawn_volume(b.world, self, b.object("plain"), touched, [&](Object* volume, bool contact) {
            return contact || b.loose("inside" + std::to_string(std::find(all.begin(), all.end(), volume) - all.begin()));
        }));
    };
});
const pcbench::Register touch_pair("touch_pair", touches(true));
const pcbench::Register touch_left("touch_left", touches(false));
const pcbench::Register seen("should_trace", [](Bench& b) {
    auto* pawn = b.object("self");
    auto* wide = b.object("wide");
    Object* sources[] = {nullptr, b.object("other"), b.object("plain"), b.object("guard"), b.object("faith")};
    return [&b, pawn, wide, sources] {
        auto* source = sources[b.loose("source") - 1];
        const uint32_t flags = b.loose("flags");
        // The callers leave out a pawn without the flag of pawns before they look at his bodies.
        const bool pawns = (flags & 1) || traced_as_other(pawn, collision_class(pawn->cls), flags);
        const bool second = object_prop(pawn, ActorCylinder) == wide;
        b.loose("ret") = pawns && (!second || second_cylinder(pawn, source, false).valid());
    };
});
// Which volumes stop whom.
const pcbench::Register volume("volume_trace", [](pcbench::Bench& b) {
    auto* volume = b.object("self");
    auto* source = b.objects.count("source") ? b.object("source") : nullptr;
    return [&b, volume, source] {
        b.loose("ret") = td_volume_allows_trace(collision_class(volume->cls), volume, source, b.loose("flags"));
    };
});
// What a ray may meet, with the rule that its flags ask for (script_line_trace gives a ray of the scripts the same one).
const pcbench::Register ray_meets("ray_meets", [](pcbench::Bench& b) {
    actor_collision_bind(b.world.linker());  // the classes of the volumes
    return [&b, self = b.object("self"), pawn = b.object("pawn"), mesh = b.object("mesh")] {
        const uint32_t flags = b.loose("flags");
        ActorLineTrace ray{pawn, flags & 0x20 ? ActorTraceTargets::Projectile : flags & 0x40 ? ActorTraceTargets::Blocking : ActorTraceTargets::World,
                           (flags & 0x8000) != 0, !(flags & 2), (flags & 0x20000) != 0, flags};
        b.loose("ret") = ray.accepts(self, mesh, CollisionSource::StaticMesh);
    };
});
// Which actor stops which.
const pcbench::Register blocked_by("blocked_by", [](pcbench::Bench& b) {
    std::vector<Object*> who;
    for (const auto* name : {"door", "crate", "she", "wall", "air", "mind", "shot", "fence", "gate", "car"}) who.push_back(b.object(name));
    return [&b, who, part = b.object("part")] {
        b.loose("ret") = blocks_source(who[b.loose("one")], who[b.loose("two")], b.loose("solid") ? part : nullptr);
    };
});
// A box swept against the cylinder of a pawn.
const pcbench::Register cylinder_sweep("cylinder_sweep", [](pcbench::Bench& b) {
    return [&b, self = b.object("self")] {
        const auto at = [&](const char* name, int n) -> float& { return b.number(std::string(name) + "+" + std::to_string(n)); };
        const auto vector = [&](const char* name, int n = 0) { return Vec3{at(name, n), at(name, n + 4), at(name, n + 8)}; };
        ActorShape shape;
        shape.kind = ActorShape::Kind::Cylinder;
        shape.component = self;
        const auto place = apt::property(self, "LocalToWorld");
        std::memcpy(&shape.location, place.data + 48, sizeof shape.location);
        const float r = b.world.get_float(self, "CollisionRadius");
        shape.half_extent = {r, r, b.world.get_float(self, "CollisionHeight")};
        CollisionHit hit{};
        const bool met = sweep_cylinder_component(shape, vector("from"), vector("to"), vector("box"), &hit);
        b.loose("ret") = !met;
        const float out[] = {hit.location.x, hit.location.y, hit.location.z, hit.normal.x, hit.normal.y, hit.normal.z, hit.time};
        for (int n = 0; n < 7; ++n) at("hit", 8 + 4 * n) = met ? out[n] : 0.f;
    };
});
const pcbench::Register actor_place("actor_place", [](pcbench::Bench& b) {
    return [&b, self = b.object("self")] {
        float matrix[16], scale[3];
        collision_actor_transform(self, matrix, scale, true);
        for (int n = 0; n < 16; ++n) b.number("place+" + std::to_string(4 * n)) = matrix[n] * (n < 12 ? scale[n / 4] : 1.f);
    };
});
// Which volumes stop a policeman.
const pcbench::Register ai_volume("ai_volume", [](pcbench::Bench& b) {
    return [&b] {
        CollisionClass cls{};
        cls.types[TdAIPawnBlocking] = true;
        b.loose("ret") = !td_volume_allows_trace(cls, nullptr, b.object("pawn"), 0);
    };
});
// What a script sees around a place: the four actors that the octree gives, in its order.
const pcbench::Register visible("visible_colliding", [](Bench& b) {
    return [&b] {
        b.loose("seen") = b.loose("rays") = 0;
        auto& w = b.world;
        const Vec3 from = b.loose("given") ? Vec3{b.number("from+0"), b.number("from+4"), b.number("from+8")}
                                           : w.get_vec(b.object("self"), "Location");
        const Class* base = b.loose("base") ? b.object("a0")->cls : nullptr;
        uint32_t n = 0;
        for (const char* label : {"self", "a0", "a1", "a2"}) {
            if (colliding_actor_in_sight(w, b.object("self"), b.object(label), base, from, b.loose("hidden")))
                b.loose("seen" + std::to_string(b.loose("seen")++)) = n;
            ++n;
        }
    };
});
// A volume with a box around his place, or far from it.
const pcbench::Register around("volume_around", [](pcbench::Bench& b) {
    auto* volume = b.object("self");
    auto* source = b.objects.count("source") ? b.object("source") : nullptr;
    return [&b, volume, source] {
        ActorShape box;
        box.kind = ActorShape::Kind::Box;
        box.half_extent = {10, 10, 10};
        if (source) box.location = b.world.get_vec(source, "Location");
        if (!b.loose("say.inside")) box.location.x += 100;
        g_volume_shapes[volume].shape = box;
        b.loose("ret") = td_volume_allows_trace(collision_class(volume->cls), volume, source, b.loose("flags"));
    };
});
// Which actors touch.
const pcbench::Register touch("touch", [](Bench& b) {
    return [&b] {
        auto &self = *b.object("self"), &other = *b.object("other");
        b.loose("ret") = b.world.get_bool(&other, "bCollideActors") && !is_based_on(&self, &other) && !is_based_on(&other, &self) &&
                         bodies_touch(b.world, actor_shape(b.world, &self), touch_shape(b.world, &other));
    };
});
const pcbench::Register radial("radial_impulse", [](Bench& b) {
    return [&b] {
        const auto vec = [&](const char* key) {
            const std::string k(key);
            return Vec3{b.number(k + "+0"), b.number(k + "+4"), b.number(k + "+8")};
        };
        const Vec3 origin = vec("origin"), given = me_radial_impulse(origin, b.number("radius"), b.number("strength"), b.loose("falloff") == 1, vec("centre"));
        b.number("event.x") = given.x;
        b.number("event.y") = given.y;
        b.number("event.z") = given.z;
    };
});
// The kind of collision of an actor. Ours also marks him for a network game, which the PC leaves to its caller.
const pcbench::Register type("collision_type", [](pcbench::Bench& b) {
    return [&b] {
        auto* actor = b.object("self");
        const bool dirty = b.world.get_bool(actor, "bNetDirty");
        set_collision_type(b.world, actor, uint8_t(b.loose("type")));
        b.world.set_bool(actor, "bNetDirty", dirty);
    };
});
}  // namespace

bool amr::me_trace::ray_of_the_case(World&, Object*, Vec3 from, Vec3 to, uint32_t flags, SweepHit& hit) {
    auto& b = *pcbench::current;
    const auto n = std::to_string(b.loose("rays")++);
    const float at[] = {from.x, from.y, from.z, to.x, to.y, to.z};
    for (int k = 0; k < 6; ++k) b.number("ray" + n + "+" + std::to_string(4 * k)) = at[k];
    b.loose("flags") = flags;
    const char* things[] = {nullptr, "wall", "a0", "a1", "a2"};
    const char* thing = things[b.loose("wall" + n)];
    hit.actor = thing ? b.object(thing) : nullptr;
    return thing != nullptr;
}
