// The contact of a pawn with a wall, his turn and his speed. Part of host_movement.cpp.
using namespace amr;
using pcbench::Bench;

namespace {
// The pawn moves in an empty world.
const pcbench::Register wall("hit_wall", [](Bench& b) {
    return [&b] {
        auto& w = b.world;
        PawnMovementInfo info{};
        TdPhysics td{w, b.object("pawn"), {}, info};
        SweepHit h{};
        h.hit = true;
        h.actor = b.object("wall");
        h.normal = {b.number("normal+0"), b.number("normal+4"), b.number("normal+8")};
        td.hit_wall(h);
    };
});
const pcbench::Register sidestep("may_sidestep", [](Bench& b) {
    return [&b] {
        PawnMovementInfo info{};
        TdPhysics td{b.world, b.object("pawn"), {}, info};
        SweepHit h{};
        h.actor = b.object("other");
        b.loose("ret") = td.may_sidestep(h);
    };
});
const pcbench::Register turn("bot_rotation", [](Bench& b) {
    return [&b] {
        PawnMovementInfo info{};
        TdPhysics td{b.world, b.object("pawn"), {}, info};
        td.rotation(b.number("dt"), {});
    };
});
const pcbench::Register speed("bot_velocity", [](Bench& b) {
    return [&b] {
        PawnMovementInfo info{};
        TdPhysics td{b.world, b.object("pawn"), {}, info};
        td.calc_velocity(b.number("dt"), b.number("limit"), b.number("friction"), b.loose("brake"));
    };
});
// One contact with a static mesh: the shape that the flags choose, then the step back.
const pcbench::Register mesh_contact("mesh_contact", [](Bench& b) {
    return [&b] {
        const auto at = [&](const char* key) {
            const std::string k = key;
            return Vec3{b.number(k + "+0"), b.number(k + "+4"), b.number(k + "+8")};
        };
        const Vec3 from = at("from"), to = at("to"), box = at("box");
        const bool ray = box.x == 0.f && box.y == 0.f && box.z == 0.f;
        SweepHit h{};
        h.time = b.number("raw");
        const bool simple = !(b.loose("flags") & 0x20100) && b.loose(ray ? "mesh+196" : "mesh+200");
        h.source = simple ? CollisionSource::Convex : CollisionSource::StaticMesh;
        me_trace::component_contact(h, from, to, box);
        b.number("hit+8") = h.location.x, b.number("hit+12") = h.location.y, b.number("hit+16") = h.location.z;
        b.number("hit+32") = h.time;
    };
});
}  // namespace
