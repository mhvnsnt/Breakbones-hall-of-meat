// The marks of bullets, and the sparks before the eye.
#include "core/me_decal_marks.h"
#include "core/me_hud_sparks.h"
#include "core/world.h"

#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
DecalFrame frame(Bench& b) {
    auto& w = b.world;
    auto* self = b.object("self");
    auto* owner = w.get_object(self, "Owner");
    const Vec3 scale = owner ? w.get_vec(owner, "DrawScale3D") : Vec3{1, 1, 1};
    const bool mirrored = w.get_bool(self, "bStaticDecal") && owner && !(0.f <= scale.z * scale.y * scale.x);
    w.set_bool(self, "bFlipBackfaceDirection", mirrored);
    return me_decal_frame(w.get_vec(self, "Location"), w.get_rot(self, "Orientation"), w.get_float(self, "DecalRotation"), w.get_float(self, "Width"),
                          w.get_float(self, "Height"), w.get_float(self, "NearPlane"), w.get_float(self, "FarPlane"), mirrored);
}
const pcbench::Register place("decal_frame", [](Bench& b) {
    return [&b] {
        const auto f = frame(b);
        auto* self = b.object("self");
        b.world.set_vec(self, "HitLocation", f.location);
        b.world.set_vec(self, "HitNormal", f.normal);
        b.world.set_vec(self, "HitTangent", f.tangent);
        b.world.set_vec(self, "HitBinormal", f.binormal);
    };
});
const pcbench::Register meets("decal_meets", [](Bench& b) {
    return [&b] {
        Vec3 corner[3];
        for (int n = 0; n < 3; ++n) {
            const auto at = [&](int k) { return b.number("corners+" + std::to_string(12 * n + 4 * k)); };
            corner[n] = {at(0), at(1), at(2)};
        }
        b.loose("ret") = me_decal_meets(frame(b), corner);
    };
});
const pcbench::Register spark("spark_place", [](Bench& b) {
    return [&b] {
        const auto turn = [&](const char* k) { return int32_t(b.loose(k)); };
        const Vec3 at = me_spark_place({b.number("origin+0"), b.number("origin+4"), b.number("origin+8")}, {turn("camera+0"), turn("camera+4"), turn("camera+8")}, b.number("side"));
        b.number("out+0") = at.x, b.number("out+4") = at.y, b.number("out+8") = at.z;
    };
});
const pcbench::Register sparks("sparks_follow", [](Bench& b) { return [&b] { me_step_hit_sparks(b.world, b.object("manager")); }; });
}  // namespace
