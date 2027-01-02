#include "me_ladder.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

#include "me_parkour.h"
#include "me_world.h"
#include "me_zipline.h"
#include "movement.h"
#include "props.h"
#include "ue_math.h"

namespace amr {
namespace {
// TdLadderVolume stores world-space samples separately from the visual
// spline. LadderSteps describes the mesh, PawnLadderLocations drives play.
struct Rungs {
    const Vec3* points;
    int count, last;
    Vec3 along, away;

    Rungs(World& w, Object* ladder) {
        auto* p = w.prop_of(ladder, "PawnLadderLocations");
        auto* inner = p && p->pk == PropKind::Array ? prop_inner(p) : nullptr;
        if (!inner || inner->pk != PropKind::Struct || prop_element_stride(inner) != sizeof(Vec3))
            throw VmError{"unexpected TdLadderVolume.PawnLadderLocations layout"};
        ScriptArray a;
        std::memcpy(&a, ladder->props + p->offset, sizeof a);
        points = static_cast<const Vec3*>(a.data);
        count = a.num;
        if (!points || count < 1) throw VmError{"empty TdLadderVolume.PawnLadderLocations"};

        const auto type = w.get_byte(ladder, "LadderType");
        // GOG 0x012aa0e0 reserves three more samples above a pipe's last grip.
        last = std::max(0, count - (type == 0 ? 1 : 4));
        const auto n = w.get_vec(ladder, "WallNormal"), d = w.get_vec(ladder, "MoveDirection");
        const float xy = w.get_float(ladder, type == 1 ? "XYOffsetPipe" : "XYOffsetLadder");
        const float z = w.get_float(ladder, type == 1 ? "ZOffsetPipe" : "ZOffsetLadder");
        along = {d.x*z, d.y*z, d.z*z};
        away = {n.x*xy, n.y*xy, n.z*xy};
    }

    Vec3 location(int i) const {
        // 0x012ab3b0 clamps to the whole array even for a pipe.
        const auto p = points[std::clamp(i, 0, count - 1)];
        return {p.x + along.x - away.x, p.y + along.y - away.y, p.z + along.z - away.z};
    }

    int closest(float z) const {
        // 0x012a9fe0 keeps the first sample on a tie.
        int best = 0;
        float distance = std::fabs(location(0).z - z);
        for (int i = 1; i < count; ++i) {
            const float dz = std::fabs(location(i).z - z);
            if (dz < distance) { best = i; distance = dz; }
        }
        return best;
    }
};

void ladder_location(Vm& vm, Frame& f, Object* ladder, uint8_t* result) {
    const int index = vm.get_int(f);
    vm.finish(f);
    const auto p = Rungs(*vm.world, ladder).location(index);
    if (result) std::memcpy(result, &p, sizeof p);
}

void last_step(Vm& vm, Frame& f, Object* ladder, uint8_t* result) {
    vm.finish(f);
    const int32_t last = Rungs(*vm.world, ladder).last;
    if (result) std::memcpy(result, &last, sizeof last);
}

template<int Direction>
void closest_step(Vm& vm, Frame& f, Object* ladder, uint8_t* result) {
    const float z = vm.get_float(f);
    vm.finish(f);
    const Rungs r(*vm.world, ladder);
    int32_t i = 0;
    if constexpr (Direction > 0) {
        // 0x012aa080 scans all samples, strictly above the supplied Z.
        while (i + 1 < r.count && r.location(i).z <= z) ++i;
    } else if constexpr (Direction < 0) {
        // 0x012a88d0 starts at GetLastStep, strictly below.
        i = r.last;
        while (i > 0 && r.location(i).z >= z) --i;
    } else i = r.closest(z);
    if (result) std::memcpy(result, &i, sizeof i);
}

}  // namespace

void register_me_ladder_natives(Vm& vm) {
    if (!vm.register_native("TdGame.TdLadderVolume.GetLadderLocation", ladder_location) ||
        !vm.register_native("TdGame.TdLadderVolume.GetLastStep", last_step) ||
        !vm.register_native("TdGame.TdLadderVolume.GetClosestStep", closest_step<0>) ||
        !vm.register_native("TdGame.TdLadderVolume.GetClosestStepUp", closest_step<1>) ||
        !vm.register_native("TdGame.TdLadderVolume.GetClosestStepDown", closest_step<-1>))
        throw std::runtime_error("missing PC ladder declaration");
}

void MeLadders::refresh(MeWorld& session) {
    auto& w = session.world;
    // Streaming can release a brush and its actor between input ticks.
    // Only reindex when packages or collision levels change, not on spawns.
    const auto revision = w.linker().binding_revision();
    const auto levels = session.volumes.size();
    if (revision == revision_ && levels == levels_) return;
    brushes_.clear();
    if (auto* type = w.linker().find_class("TdGame.TdLadderVolume")) {
        size_t slot = 0;
        while (auto* volume = w.next_actor_of_class(type, &slot)) {
            auto* p = w.prop_of(volume, "BrushComponent");
            if (!p || p->pk != PropKind::Component || !volume->props) continue;
            Object* brush = nullptr;
            std::memcpy(&brush, volume->props + p->offset, sizeof brush);
            if (brush) brushes_.push_back({volume, brush});
        }
    }
    revision_ = revision;
    levels_ = levels;
}

namespace {
// UTdMove_Climb::TickMove (0x0120abe0), up to the tick of the class above. A fast way down
// accelerates under half gravity until the player eases off the stick or the next frame would
// reach the bottom two steps. Otherwise the clip carries her, and without a clip she stands still.
void climb_down_fast(World& w, Object* pawn, Object* move, float dt) {
    auto v = w.get_vec(pawn, "Velocity");
    if (!w.get_bool(pawn, "bClimbDownFast")) {
        if (!w.get_bool(move, "bIsPlayingAnimation")) {
            v.z = 0.f;
            w.set_vec(pawn, "Velocity", v);
        }
        return;
    }
    v.z = float(me_pawn_gravity_wide(w, pawn) * dt * .5f + v.z);
    w.set_vec(pawn, "Velocity", v);
    if (w.get_byte(pawn, "MoveActionHint") == 4 && w.get_bool(pawn, "bMoveActionMax") &&
        Rungs(w, w.get_object(move, "Ladder")).closest(v.z * dt + w.get_vec(pawn, "Location").z) >= 2) return;
    w.event(move, "StopClimbDownFast");
}
}  // namespace

void me_tick_climb(World& w, Object* pawn, Object* move, float dt) {
    if (w.get_bool(pawn, "bClimbDownFast") && !w.is_live(w.get_object(move, "Ladder"))) return void(w.event(move, "LetGo"));
    climb_down_fast(w, pawn, move, dt);
}

bool MeLadders::transfer(MeWorld& session, Object* pawn, Object* move, uint8_t hint, Vec3 (&out)[3]) const {
    auto& w = session.world;
    const bool found = me_transfer_to_ladder(w, pawn, move, hint, brushes_, [&](const MeLadderBrush& b, const Vec3& start, const Vec3& end, const Vec3& extent, float& time) {
        const auto hit = session.volumes.trace(start, end, extent, b.component);
        time = hit.time;
        return hit.hit;
    }, out);
    if (found) w.set_byte(move, "TransferMove", 22);
    return found;
}

bool me_transfer_to_ladder(World& w, Object* pawn, Object* move, uint8_t hint, const std::vector<MeLadderBrush>& brushes,
                           const MeLadderTrace& trace, Vec3 (&out)[3]) {
    // UTdMove_GrabTransfer 0x01208520 searches movement volumes before
    // ledges. Without a lateral stick hint the controller supplies the ray.
    w.set_object(move, "TransferLadder", nullptr);
    if (brushes.empty() || hint == 3) return false;
    // Her own right side or the way of the view, flattened: a view up or down keeps the whole length.
    const auto facing = w.get_rot(hint ? pawn : w.get_object(pawn, "Controller"), "Rotation");
    float axes[3][3];
    rot_axes(facing.pitch, facing.yaw, facing.roll, axes[0], axes[1], axes[2]);
    const float* side = axes[hint ? 1 : 0];
    const float sign = hint == 1 ? -1.f : 1.f;
    const auto way = me_safe_normal({side[0] * sign, side[1] * sign, side[2] * sign}, true);
    const float x = way.x, y = way.y;
    auto extent = actor_shape(w, pawn).half_extent;
    extent.z = w.get_float(move, "HandPlantExtentCheckHeight");
    const auto pos = w.get_vec(pawn, "Location");
    const float lead = 2.f * w.get_float(move, "HandPlantExtentCheckWidth");
    const float range = w.get_float(move, "Allowed2DTransferDistance");
    const auto defaults = actor_shape(w, pawn->cls->cdo).half_extent;
    const Vec3 start{pos.x + x*lead, pos.y + y*lead,
                     pos.z + w.get_float(move, "HandPlantCheckHeight") - defaults.z};
    const Vec3 end{start.x + x*range, start.y + y*range, start.z};
    auto* origin = w.get_byte(pawn, "MovementState") == 21 ? w.get_object(me_move_at(w, pawn, 21), "Ladder") : nullptr;
    // 0x01208900 goes through the hits, nearest first, and keeps the last one: the farthest ladder.
    Object* found = nullptr;
    float best = 0.f;
    for (const auto& b : brushes) {
        if (b.volume == origin || !w.is_live(b.volume) || !w.get_bool(b.volume, "bCollideActors")) continue;
        float time = 0.f;
        if (trace(b, start, end, extent, time) && (!found || time > best)) { found = b.volume; best = time; }
    }
    if (!found) return false;
    const Rungs r(w, found);
    const auto center = w.get_vec(found, "Center");
    out[0] = r.location(std::min(r.closest(pos.z), r.last));
    out[1] = w.get_vec(found, "WallNormal");
    out[2] = {center.x, center.y, start.z};
    w.set_object(move, "TransferLadder", found);
    return true;
}
}  // namespace amr
