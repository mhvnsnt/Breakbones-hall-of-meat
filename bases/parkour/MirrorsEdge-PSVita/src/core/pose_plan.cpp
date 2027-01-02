#include "pose_plan.h"

#include "detmath.h"
#include "ue_math.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "animtree.h"

namespace amr {
bool pose_steps_slow = std::getenv("ME_POSE_STEPS_SLOW") != nullptr;

namespace {
// Never destroyed: a static owner can go after it.
std::vector<PlanReader*>& readers() {
    static auto& list = *new std::vector<PlanReader*>;
    return list;
}
}  // namespace
namespace {
// The formulas of skelmesh.cpp and anim_sampling.h, here so that the compiler sees them: a rotation then stays in registers.
// Same operations in the same order, so the same bytes.
inline Quat unit(const Quat& q) {
    const float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (n < 1e-20f) return Quat{};
    const float s = 1.0f / n;
    return {q.x * s, q.y * s, q.z * s, q.w * s};
}
inline Quat times(const Quat& a, const Quat& b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline Quat between(const Quat& a, const Quat& b, float t) {
    const float s = 1.f - t;
    if (a.x*b.x + a.y*b.y + a.z*b.z + a.w*b.w < 0.f) t = -t;
    return unit({s*a.x + t*b.x, s*a.y + t*b.y, s*a.z + t*b.z, s*a.w + t*b.w});
}
inline Vec3 between(const Vec3& a, const Vec3& b, float t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
}
// By a rotation that is already of length one.
inline Vec3 rotated(const Quat& u, const Vec3& v) {
    const Vec3 c{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
    const Vec3 d{u.y * c.z - u.z * c.y, u.z * c.x - u.x * c.z, u.x * c.y - u.y * c.x};
    const float s = 2.0f * u.w;
    return {v.x + (c.x * s + d.x * 2.0f), v.y + (c.y * s + d.y * 2.0f), v.z + (c.z * s + d.z * 2.0f)};
}
// The arrays of one PoseAcc. Their addresses stay in registers while the loops write numbers.
struct PoseRows {
    Vec3* pos;
    Quat* rot;
    float* weight;
    PoseRows(PoseAcc& pose) : pos(pose.pos.data()), rot(pose.rot.data()), weight(pose.weight.data()) {}
    Vec3 place(size_t b, const BoneXform& rest) const {
        const float w = weight[b];
        if (w <= 1e-6f) return rest.pos;
        const Vec3 p = pos[b];
        return w == 1.f ? p : Vec3{p.x / w, p.y / w, p.z / w};
    }
    Quat turn(size_t b, const BoneXform& rest) const { return weight[b] <= 1e-6f ? rest.rot : unit(rot[b]); }
    // PoseAcc::add_bone. The first of a bone with the weight 1 goes in as it is.
    void add(size_t b, const Vec3& p, const Quat& q, float w) const {
        if (w <= 0.f) return;
        const float had = weight[b];
        weight[b] = had + w;
        if (had <= 0.f) {
            if (w == 1.f) {
                pos[b] = p, rot[b] = q;
                return;
            }
            pos[b] = {p.x * w, p.y * w, p.z * w};
            rot[b] = {q.x * w, q.y * w, q.z * w, q.w * w};
            return;
        }
        const Vec3 at = pos[b];
        const Quat to = rot[b];
        pos[b] = {at.x + p.x * w, at.y + p.y * w, at.z + p.z * w};
        const float k = to.x * q.x + to.y * q.y + to.z * q.z + to.w * q.w < 0.f ? -1.f : 1.f;
        rot[b] = {to.x + q.x * k * w, to.y + q.y * k * w, to.z + q.z * k * w, to.w + q.w * k * w};
    }
};
}  // namespace
PlanReader::PlanReader() { readers().push_back(this); }
PlanReader::~PlanReader() {
    auto& list = readers();
    list.erase(std::remove(list.begin(), list.end(), this), list.end());
}
void PlanReader::settle_all() {
    for (auto* reader : readers()) reader->settle();
}

BoneXform ClipPose::root_at(float t) const {
    const size_t root_bone = size_t(mesh->root_motion_bone);
    BoneXform r = root_bone < mesh->bones.size() ? reference->bones[root_bone].ref : BoneXform{};
    if (root_bone + 1 < clip->bone_track_offsets.size())
        for (int ti = clip->bone_track_offsets[root_bone]; ti < clip->bone_track_offsets[root_bone + 1]; ++ti) {
            const int track = clip->bone_tracks[size_t(ti)];
            if (size_t(track) < clip->seq.tracks.size())
                sample_track(clip->seq.tracks[size_t(track)], t, length, looping, &r.pos, &r.rot,
                             clip->seq.basis(root_bone));
        }
    return r;
}

// UTdAnimNodeSequence::vf_140 01212590.
BoneXform ClipPose::bone(size_t b, PoseSampler& sampler, const float (*m)[4]) const {
    BoneXform x = clip_bone(int(b) == copy_to ? size_t(copy_from) : b, sampler, m);
    if (offset) offset->apply(b, x);
    return x;
}

BoneXform ClipPose::clip_bone(size_t b, PoseSampler& sampler, const float (*m)[4]) const {
    BoneXform x = reference->bones[b].ref;
    if (b + 1 >= clip->bone_track_offsets.size()) return x;
    for (int ti = clip->bone_track_offsets[b]; ti < clip->bone_track_offsets[b + 1]; ++ti) {
        const int t = clip->bone_tracks[size_t(ti)];
        if (size_t(t) >= clip->seq.tracks.size()) continue;
        const auto& track = clip->seq.tracks[size_t(t)];
        if (pose_steps_slow || !sampler.pc) {
            sampler.sample(track, b, x);
            continue;
        }
        if (!track.pos.empty()) {
            const auto k = sampler.keys(track.pos.size());
            x.pos = between(track.pos[k.first], track.pos[k.second], k.fraction);
        }
        if (!track.rot.empty()) {
            const auto k = sampler.keys(track.rot.size());
            const auto q = between(track.rot[k.first], track.rot[k.second], k.fraction);
            x.rot = b == 0 ? q : Quat{-q.x, -q.y, -q.z, q.w};
        }
    }
    // UAnimNodeSequence root bone handling: RBA_Default (0) keeps the
    // animated root, RBA_Discard (1) and RBA_Translate (2) lock that axis
    // to the first frame, and RBA_Translate also extracts the delta from
    // PreviousTime to CurrentTime as root motion (in component axes,
    // through the mesh RotOrigin). The root-motion bone is RefBox on a
    // mesh with bUseRefBoxBone (SPEC-W1-vorpal-slide-and-pose), else 0.
    const bool root = b == size_t(mesh->root_motion_bone);
    // 0x00d052d0: before the options, so an axis that they lock is at the first frame all the same (0x00d04139). A root
    // without a track keeps its rest and none of the settings (0x00d051b6).
    const bool ruled = root && clip->bone_track_offsets[b] < clip->bone_track_offsets[b + 1];
    if (ruled && rules.from_first) {
        const Vec3 first = root_at(0.f).pos;
        x.pos = {x.pos.x - first.x, x.pos.y - first.y, x.pos.z - first.z};
    }
    if (root && still) x.rot = root_at(0.0f).rot;
    if (root && (options[0] || options[1] || options[2])) {
        const auto initial = root_at(0.0f);
        const Vec3 first = quat_rotate(mesh_to_comp, initial.pos);
        Vec3 current = quat_rotate(mesh_to_comp, x.pos);
        if (options[0]) current.x = first.x;
        if (options[1]) current.y = first.y;
        if (options[2]) current.z = first.z;
        x.pos = quat_rotate(comp_to_mesh, current);
    }
    if (ruled) rules.finish(x);  // 0x00d05365
    if (b == 1 && m)  // 00D053D0: the hips, only their place
        x.pos = {x.pos.x * m[0][0] + x.pos.y * m[1][0] + x.pos.z * m[2][0] + m[3][0],
                 x.pos.x * m[0][1] + x.pos.y * m[1][1] + x.pos.z * m[2][1] + m[3][1],
                 x.pos.x * m[0][2] + x.pos.y * m[1][2] + x.pos.z * m[2][2] + m[3][2]};
    return x;
}

void AimPose::apply(const AimLayout& layout, const SkelMesh& reference, const BoneSet* wanted, PoseAcc& pose,
                    std::vector<BoneXform>& comp) const {
    const int column = at[0] >= 0.f, row = at[1] >= 0.f;
    const float across = at[0] >= 0.f ? at[0] : at[0] + 1.f, up = at[1] >= 0.f ? at[1] : at[1] + 1.f;
    const auto mix = [](const BoneXform& a, const BoneXform& b, float t) {
        const float s = 1.f - t;
        const float k = a.rot.x*b.rot.x + a.rot.y*b.rot.y + a.rot.z*b.rot.z + a.rot.w*b.rot.w < 0.f ? -s : s;
        BoneXform m;
        m.rot = {a.rot.x*k + b.rot.x*t, a.rot.y*k + b.rot.y*t, a.rot.z*k + b.rot.z*t, a.rot.w*k + b.rot.w*t};
        m.pos = {a.pos.x*s + b.pos.x*t, a.pos.y*s + b.pos.y*t, a.pos.z*s + b.pos.z*t};
        return m;
    };
    const auto& list = *bones;
    comp.resize(list.size());
    for (size_t i = 0; i < list.size(); ++i) {
        const auto& entry = list[i];
        if (wanted && !wanted->has(entry.bone)) continue;
        const auto local = pose.bone(entry.bone, reference.bones[entry.bone].ref);
        const auto* parent = entry.parent >= 0 ? &comp[size_t(entry.parent)] : nullptr;
        comp[i] = parent ? xform_mul(*parent, local) : local;
        if (!entry.poses) continue;
        const auto corner = [&](int x, int y) {
            const uint8_t* from = entry.poses + layout.pose[x][y];
            BoneXform one;
            std::memcpy(&one.rot, from + layout.turn, sizeof one.rot);
            std::memcpy(&one.pos, from + layout.move, sizeof one.pos);
            return one;
        };
        const auto change = mix(mix(corner(column, row), corner(column + 1, row), across),
                                mix(corner(column, row + 1), corner(column + 1, row + 1), across), up);
        if (change.rot.w * change.rot.w < 1.f)
            comp[i].rot = quat_normalize(quat_mul(quat_normalize(change.rot), comp[i].rot));
        comp[i].pos = {comp[i].pos.x + change.pos.x, comp[i].pos.y + change.pos.y, comp[i].pos.z + change.pos.z};
        BoneXform to = comp[i];
        if (parent) {
            const Quat back{-parent->rot.x, -parent->rot.y, -parent->rot.z, parent->rot.w};
            to.rot = quat_mul(back, comp[i].rot);
            to.pos = quat_rotate(back, {comp[i].pos.x - parent->pos.x, comp[i].pos.y - parent->pos.y,
                                        comp[i].pos.z - parent->pos.z});
        }
        pose.pos[entry.bone] = to.pos;
        pose.rot[entry.bone] = to.rot;
        pose.weight[entry.bone] = 1.f;
    }
}

// 00CF8D40 takes one side whole below and above these.
constexpr float kMaskNone = 1e-5f, kMaskAll = .99999f;

BoneXform mask_bone(const PoseAcc& a, const PoseAcc& b, size_t bone, const BoneXform& reference, float child2,
                    const std::vector<float>& weight, bool pc) {
    float per = child2;
    if (bone < weight.size()) per = child2 * weight[bone];
    if (pc && (per <= kMaskNone || per >= kMaskAll)) return (per <= kMaskNone ? a : b).bone(bone, reference);
    const BoneXform xa = a.bone(bone, reference);
    const BoneXform xb = b.bone(bone, reference);
    BoneXform x;
    x.pos = Vec3{xa.pos.x + (xb.pos.x - xa.pos.x) * per,
                 xa.pos.y + (xb.pos.y - xa.pos.y) * per,
                 xa.pos.z + (xb.pos.z - xa.pos.z) * per};
    x.rot = anim_rotation(xa.rot, xb.rot, per, pc);
    return x;
}

void BoneMask::sort_bones() {
    none = all = {};
    for (size_t b = 0; b < BoneSet::limit; ++b) {
        const float share = b < weight.size() ? weight[b] : 1.f;
        if (share == 0.f) none.set(b);
        if (share == 1.f) all.set(b);
    }
}

std::vector<uint8_t> BoneMask::set_branches(const std::vector<int>& first, bool below, const SkelMesh& mesh) {
    const size_t count = mesh.bones.size();
    const auto starts = [&](int bone) { return std::find(first.begin(), first.end(), bone) != first.end(); };
    weight.assign(count, 0.f);
    std::vector<uint8_t> edge(count, 0);
    for (size_t b = 0; b < count; ++b) {
        const int parent = mesh.bones[b].parent;
        if (below ? b && starts(parent) : starts(int(b))) weight[b] = 1.f;
        else if (b && parent >= 0) weight[b] = weight[size_t(parent)];
        // The PC compares with the bone before it in the list, not with the parent.
        if (b && weight[b] != weight[b - 1])
            for (int up = int(b); up >= 0 && !edge[size_t(up)]; up = mesh.bones[size_t(up)].parent) edge[size_t(up)] = 1;
    }
    sort_bones();
    std::vector<uint8_t> bones;
    for (size_t b = 0; b < count; ++b)
        if (edge[b]) bones.push_back(uint8_t(b));
    return bones;
}

bool BoneMask::set_body(const std::vector<uint8_t>& bones, const SkelMesh& mesh) {
    body.clear();
    turned = {};
    bool fits = bones.size() <= max_body;
    for (size_t i = 0; fits && i < bones.size(); ++i) {
        const size_t bone = bones[i];
        if (!(fits = bone < mesh.bones.size())) break;
        const int above = mesh.bones[bone].parent;
        int parent = -1;
        if (above >= 0) {
            for (parent = int(body.size()) - 1; parent >= 0 && body[size_t(parent)].bone != above;) --parent;
            if (!(fits = parent >= 0)) break;
        }
        body.push_back({uint16_t(bone), int16_t(parent)});
        // A bone whose line of parents is all from the first pose keeps it.
        if ((bone < weight.size() ? weight[bone] : 1.f) != 0.f || (above >= 0 && turned.has(size_t(above))))
            turned.set(bone);
    }
    if (!fits) {
        body.clear();
        turned = {};
    }
    return fits;
}

namespace {
// The bones that mask_pose reads in each pose for the ones it turns.
struct BodyNeed {
    BoneSet any, a, b;
    BodyNeed(const BoneMask& mask, float child2, const BoneSet& wanted) {
        if (child2 <= kMaskNone) return;
        for (size_t i = mask.body.size(); i-- > 0;) {
            const size_t bone = mask.body[i].bone;
            if (wanted.has(bone) && mask.turned.has(bone)) any.set(bone);
            if (!any.has(bone)) continue;
            const float per = child2 * (bone < mask.weight.size() ? mask.weight[bone] : 1.f);
            if (per < kMaskAll) a.set(bone);
            if (per > kMaskNone) b.set(bone);
            if (mask.body[i].parent < 0) continue;
            const size_t parent = mask.body[size_t(mask.body[i].parent)].bone;
            any.set(parent);
            if (a.has(bone)) a.set(parent);
            if (b.has(bone)) b.set(parent);
        }
    }
};
}  // namespace

void mask_pose(const PoseAcc& a, const PoseAcc& b, const SkelMesh& reference, const BoneMask& mask, float child2,
               const BoneSet& wanted, float weight, PoseAcc& into) {
    if (child2 <= kMaskNone) child2 = 0.f;
    const bool turns = child2 > 0.f && &a != &b && !mask.body.empty();
    (turns ? wanted.without(mask.turned) : wanted).each([&](size_t bone) {
        const auto x = mask_bone(a, b, bone, reference.bones[bone].ref, child2, mask.weight, true);
        into.add_bone(bone, x.pos, x.rot, weight);
    });
    if (!turns) return;
    const BodyNeed need(mask, child2, wanted);
    using Turns = std::array<Quat, BoneMask::max_body>;
    Turns of_a, of_b, mixed;
    for (size_t i = 0; i < mask.body.size(); ++i) {
        const size_t bone = mask.body[i].bone;
        if (!need.any.has(bone)) continue;
        const int parent = mask.body[i].parent;
        const auto& rest = reference.bones[bone].ref;
        const auto turn = [&](const PoseAcc& pose, const Turns& body) {
            const auto local = pose.bone(bone, rest).rot;
            return parent < 0 ? local : quat_mul(body[size_t(parent)], local);
        };
        if (need.a.has(bone)) of_a[i] = turn(a, of_a);
        if (need.b.has(bone)) of_b[i] = turn(b, of_b);
        const float per = child2 * (bone < mask.weight.size() ? mask.weight[bone] : 1.f);
        mixed[i] = per <= kMaskNone ? of_a[i] : per >= kMaskAll ? of_b[i] : anim_rotation(of_a[i], of_b[i], per, true);
        if (!wanted.has(bone) || !mask.turned.has(bone)) continue;
        auto x = mask_bone(a, b, bone, rest, child2, mask.weight, true);
        x.rot = mixed[i];
        if (parent >= 0) {
            const auto& up = mixed[size_t(parent)];
            x.rot = quat_mul({-up.x, -up.y, -up.z, up.w}, x.rot);
        }
        into.add_bone(bone, x.pos, x.rot, weight);
    }
}

void BoneTurn::apply(BoneXform& bone) const {
    // GOG D134C0, D1B74C: space 4 inverts the current SpaceBase.
    // The non-additive branch multiplies BoneRotation by its
    // inverse (UE row vectors), preserving the bone origin.
    const auto target = quat_mul(bone.rot, turn);
    // D1ECE6..D1EE9D blends along the short arc and normalizes.
    bone.rot = strength >= 1.f ? target : anim_rotation(bone.rot, target, strength, true);
}

namespace {
Vec3 sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 along(Vec3 a, Vec3 d, float s) { return {a.x + d.x * s, a.y + d.y * s, a.z + d.z * s}; }
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
Quat inverse(const Quat& q) { return {-q.x, -q.y, -q.z, q.w}; }

BoneXform in_component(const SkelMesh& mesh, const BoneXform* local, int bone) {
    BoneXform out;
    for (int b = bone; b >= 0; b = b ? mesh.bones[size_t(b)].parent : -1) out = xform_mul(local[b], out);
    return out;
}
}  // namespace

// GOG 00D134C0: the space of the bone is the one it had before its own rotation.
void BoneShift::apply(const SkelMesh& mesh, BoneXform* local) const {
    auto& bone = local[this->bone];
    const auto turn = own_space ? bone.rot : inverse(in_component(mesh, local, mesh.bones[this->bone].parent).rot);
    bone.pos = along(bone.pos, quat_rotate(turn, shift), std::min(strength, 1.f));
}

// GOG D134C0 with the turn in space 2 (the component) and the place in space 0 (the world), here along the mesh too.
void BoneAim::apply(const SkelMesh& mesh, BoneXform* local) const {
    auto& bone = local[this->bone];
    const auto parent = in_component(mesh, local, mesh.bones[this->bone].parent).rot;
    const auto target = quat_mul(inverse(parent), quat_mul(turn, quat_mul(parent, bone.rot)));
    bone.rot = strength >= 1.f ? target : anim_rotation(bone.rot, target, strength, true);
    bone.pos = along(bone.pos, quat_rotate(inverse(parent), shift), std::min(strength, 1.f));
}

float HeadTurn::lift(const SkelMesh& mesh, const BoneXform* local, size_t eye, Vec3 target) const {
    const auto up = [&](Vec3 d) {
        d = quat_rotate(to_world, d);
        const float v[] = {d.x, d.y, d.z};
        int32_t out[3];
        vector_to_rot(v, out);
        return out[0];
    };
    const int32_t most = up(sub(target, in_component(mesh, local, int(eye)).pos));
    const int32_t own = up(quat_rotate(in_component(mesh, local, int(head)).rot, {0, 0, 1}));
    return std::min(std::max(float(int16_t(most) - int16_t(own)) * .00025f, -1.f), 1.f);
}

float Lids::place(bool lower, float lift) const {
    const auto open = [&](int lid) { return lift < 0.f ? -fall[lid] * lift : rise[lid] * lift; };
    if (shut <= 0.f) return open(lower);
    const auto low = [&](float part) {
        return part > 0.f ? std::min(open(1), part * (closed[1] + open(1))) : open(1);
    };
    // The upper lid closes on the place that the lower one had a tick ago.
    return lower ? low(shut) : std::max(open(0), shut * (closed[0] + low(shut_before)));
}

void HeadTurn::apply(const SkelMesh& mesh, BoneXform* local) const {
    const auto above = in_component(mesh, local, mesh.bones[head].parent).rot;
    const auto breast = in_component(mesh, local, int(chest)).rot;
    const auto heading = [&](const Quat& bone) {  // of its third axis, in the world
        const Vec3 d = quat_rotate(quat_mul(to_world, bone), {0, 0, 1});
        const float v[] = {d.x, d.y, d.z};
        int32_t out[3];
        vector_to_rot(v, out);
        return out[1];
    };
    const int32_t turned = int16_t(heading(quat_mul(above, local[head].rot)) - heading(breast));
    const int32_t rest = std::min(std::max(yaw - turned, least), most);
    if (pitch_strength > 1.e-5f)
        BoneTurn{head, quat_from_rot({-pitch & ~3, 0, 0}), pitch_strength}.apply(local[head]);
    if (yaw_strength > 1.e-5f) {  // around the axes of the chest
        const auto side = quat_mul(inverse(above), breast);
        const auto turn = quat_mul(quat_mul(side, quat_from_rot({0, 0, -rest & ~3})), inverse(side));
        const auto target = quat_normalize(quat_mul(turn, local[head].rot));
        local[head].rot = yaw_strength >= 1.f ? target : anim_rotation(local[head].rot, target, yaw_strength, true);
    }
}

void EyeTurn::apply(const SkelMesh& mesh, BoneXform* local) const {
    const auto unit = [](Vec3 v) {
        const float size = std::sqrt(dot(v, v));
        return size > 1e-4f ? Vec3{v.x / size, v.y / size, v.z / size} : Vec3{};
    };
    const auto& rest_bone = mesh.bones[bone];
    const auto above = in_component(mesh, local, rest_bone.parent);
    const auto now = xform_mul(above, local[bone]);
    const Vec3 axis{0, 0, axis_flipped ? -1.f : 1.f};
    const auto rest = unit(along(quat_rotate(quat_mul(above.rot, rest_bone.ref.rot), axis), rest_tweak, 1.f));
    auto sight = unit(sub(target, now.pos));
    if (!dot(sight, sight) || !dot(rest, rest)) return;
    if (dot(rest, sight) < detmath::cos(reach)) {
        const auto away = unit(sub(sight, along({}, rest, dot(rest, sight))));
        sight = along(along({}, rest, detmath::cos(reach)), away, detmath::sin(reach));
    }
    Quat turned;
    if (level) {
        const auto z = axis_flipped ? along({}, sight, -1.f) : sight;
        const auto side = cross(sight, up);
        if (dot(side, side) < 1e-8f) return;
        const auto y = along({}, unit(cross(side, sight)), up_flipped ? -1.f : 1.f), x = cross(y, z);
        turned = quat_from_axes(x, y);
    } else {  // the shortest way
        const auto from = quat_rotate(now.rot, axis);
        const auto c = cross(from, sight);
        const float w = 1.f + dot(from, sight);
        if (w < 1e-4f) return;
        turned = quat_mul(quat_normalize({c.x, c.y, c.z, w}), now.rot);
    }
    const auto goal = quat_normalize(quat_mul(inverse(above.rot), turned));
    local[bone].rot = strength >= 1.f ? goal : anim_rotation(local[bone].rot, goal, strength, true);
}

// USkelControlLimb::CalculateNewBoneTransforms, 00D15120, and what UTdSkelControlLimb adds to it at 012229D0. The result
// blends into the pose of before as in 00D1E430: bone by bone, each on its parent.
void LimbPull::apply(const SkelMesh& mesh, BoneXform* local) const {
    constexpr float least = 1e-4f;
    const auto above = in_component(mesh, local, mesh.bones[arm].parent);
    const auto high = xform_mul(above, local[arm]), low = xform_mul(high, local[forearm]), wrist = xform_mul(low, local[hand]);
    const size_t index[] = {arm, forearm, hand};
    const auto blend = [&](const BoneXform (&bones)[3]) {
        for (int i = 0; i < 3; ++i) {
            const auto& parent = i ? bones[i - 1] : above;
            const auto undo = inverse(parent.rot);
            BoneXform now{quat_mul(undo, bones[i].rot), quat_rotate(undo, sub(bones[i].pos, parent.pos))};
            auto& was = local[index[i]];
            if (strength < .99999f)
                now = {anim_rotation(was.rot, now.rot, strength, true), along(was.pos, sub(now.pos, was.pos), strength)};
            was = now;
        }
    };
    if (!bends) {
        const BoneXform bones[] = {high, low, {turns ? turn : wrist.rot, wrist.pos}};
        return blend(bones);
    }
    const auto space = from < 0 ? BoneXform{} : size_t(from) == hand ? wrist : in_component(mesh, local, from);
    const auto end = sub(along(space.pos, quat_rotate(space.rot, place), 1.f), high.pos);
    const auto target = sub(elbow_on_arm ? along(low.pos, quat_rotate(low.rot, elbow), 1.f) : elbow, high.pos);
    const float upper = std::sqrt(dot(local[forearm].pos, local[forearm].pos));
    const float lower = std::sqrt(dot(local[hand].pos, local[hand].pos));
    if (upper <= 0.f) return;
    float reach = std::sqrt(dot(end, end));
    Vec3 way{1, 0, 0}, side{0, 1, 0}, normal{0, 0, 1};
    if (reach >= least) way = along({}, end, 1.f / reach);
    else reach = least;
    if (dot(target, target) >= least * least) {
        normal = cross(way, target);
        side = along(target, way, -dot(target, way));
        if (dot(normal, normal) < least * least) {  // a straight arm has no plane: 0116E730 chooses one
            const bool high_way = std::abs(way.z) > std::abs(way.x) && std::abs(way.z) > std::abs(way.y);
            normal = high_way ? Vec3{1, 0, 0} : Vec3{0, 0, 1};
            normal = along(normal, way, -dot(normal, way));
            side = cross(normal, way);
        }
        normal = along({}, normal, 1.f / std::sqrt(dot(normal, normal)));
        side = along({}, side, 1.f / std::sqrt(dot(side, side)));
    }
    if (joint_flipped) normal = along({}, normal, -1.f);
    Vec3 joint = along({}, way, upper), tip = along({}, way, reach);
    if (reach > upper + lower) {
        tip = along({}, way, upper + lower);
    } else {
        const float c = (reach * reach + upper * upper - lower * lower) / (2.f * upper * reach);
        if (std::abs(c) > 1.f) {
            // Too close for a triangle: the shorter bone folds back.
            if (upper <= lower) joint = along({}, way, -upper), tip = along(joint, way, lower);
            else tip = along(joint, way, -lower);
        } else {
            joint = along(along({}, way, upper * c), side, upper * std::sqrt(1.f - c * c));
        }
    }
    const float sign = from_hand ? -1.f : 1.f;
    const auto turned_to = [&](Vec3 way_of_bone) {
        const auto bone = along({}, way_of_bone, sign);
        if (!along_y) return quat_from_axes(bone, normal);
        return quat_from_axes(normal, bone);
    };
    BoneXform bones[] = {{turned_to(joint), high.pos},
                         {turned_to(sub(tip, joint)), along(high.pos, joint, 1.f)},
                         {turns ? turn : takes_turn && from >= 0 ? space.rot : wrist.rot, along(high.pos, tip, 1.f)}};
    if (keeps_roll) {
        // The direction of the solution with the roll of before, in the three angles of the engine.
        auto turned = rot_from_quat(bones[0].rot);
        turned.roll = rot_from_quat(high.rot).roll;
        bones[0].rot = quat_from_rot(turned);
    }
    blend(bones);
}

void apply_controls(const std::vector<FaceMove>& face, const std::vector<BoneShift>& shifts, const std::vector<LimbPull>& limbs, const std::vector<BoneTurn>& turns,
                    const std::vector<BoneAim>& arms,
                    const HeadLook& look, const SkelMesh& mesh, const BoneSet* bones, BoneXform* local) {
    const auto wanted = [&](size_t bone) { return !bones || bones->has(bone); };
    const auto of_hand = [&](size_t bone) {
        return std::any_of(limbs.begin(), limbs.end(), [&](const auto& limb) { return limb.hand == bone; });
    };
    for (const auto& move : face)
        if (wanted(move.bone)) move.apply(local[move.bone]);
    for (const auto& shift : shifts)
        if (wanted(shift.bone)) shift.apply(mesh, local);
    for (const auto& turn : turns)
        if (wanted(turn.bone) && !of_hand(turn.bone)) turn.apply(local[turn.bone]);
    // Their own sway turns them in their own space, so it may come first.
    for (const auto& arm : arms)
        if (wanted(arm.bone)) arm.apply(mesh, local);
    for (const auto& limb : limbs)
        if (limb.before_springs && wanted(limb.hand)) limb.apply(mesh, local);
    for (const auto& turn : turns)
        if (wanted(turn.bone) && of_hand(turn.bone)) turn.apply(local[turn.bone]);
    for (const auto& limb : limbs)
        if (!limb.before_springs && wanted(limb.hand)) limb.apply(mesh, local);
    if (look.head.head && wanted(look.head.head)) {
        look.unturned = local[look.head.head];
        look.head.apply(mesh, local);
    }
    if (std::any_of(look.lid_moves.begin(), look.lid_moves.end(), [&](const auto& lid) { return wanted(lid.bone); })) {
        std::swap(look.unturned, local[look.head.head]);
        const float lift = look.head.lift(mesh, local, look.eye_joint, look.target);
        std::swap(look.unturned, local[look.head.head]);
        for (const auto& lid : look.lid_moves)
            if (wanted(lid.bone))
                BoneShift{lid.bone, {0, lid.side * look.lids.place(lid.lower, lift), 0}, true, lid.strength}.apply(mesh, local);
    }
    for (const auto& eye : look.eyes)
        if (wanted(eye.bone)) eye.apply(mesh, local);
}

void SwingPose::apply(BoneXform& bone, const Quat& comp_to_mesh) const {
    auto add_translation = [&](Vec3 offset, float alpha) {
        bone.pos.x += offset.x * alpha;
        bone.pos.y += offset.y * alpha;
        bone.pos.z += offset.z * alpha;
    };
    if (strength > 0.f) {
        BoneTurn{0, quat_from_rot(turn), strength}.apply(bone);
        // D1361A..D1375C adds a direction (w=0). D1B6D0..D1B7B8
        // cancels the owner transform and strips scale. Undo the
        // component rotation, then the import basis, in that order.
        if (shift.x || shift.y || shift.z) {
            Vec3 local = shift;
            if (component.pitch || component.yaw || component.roll) {
                const auto q = quat_from_rot(component);
                local = quat_rotate({-q.x, -q.y, -q.z, q.w}, shift);
            }
            add_translation(quat_rotate(comp_to_mesh, local), std::min(strength, 1.f));
        }
    }
    // TdMove_Swing.StartMove @38 sets the grip in bone space. The next
    // control uses the resulting root rotation and its own blend weight.
    if (grip > 0.f) add_translation(quat_rotate(bone.rot, grip_shift), std::min(grip, 1.f));
}

void PosePlan::clear() {
    steps.clear();
    clips.clear();
    aims.clear();
    legs.clear();
    turns.clear();
    arms.clear();
    shifts.clear();
    limbs.clear();
    feet.clear();
    look.clear();
    face.clear();
    poses = 0;
    discard_root = swings = false;
}

namespace {
BodyRows body_rows(const BoneMask& mask, float child2, const BoneSet& wanted) {
    BodyRows rows;
    if (child2 <= kMaskNone) return rows;
    for (size_t i = mask.body.size(); i-- > 0;) {
        const auto [bone, parent] = mask.body[i];
        const uint32_t row = uint32_t(1) << i;
        if (wanted.has(bone) && mask.turned.has(bone)) rows.any |= row;
        if (!(rows.any & row)) continue;
        const float per = child2 * (bone < mask.weight.size() ? mask.weight[bone] : 1.f);
        if (per < kMaskAll) rows.a |= row;
        if (per > kMaskNone) rows.b |= row;
        if (parent < 0) continue;
        const uint32_t up = uint32_t(1) << parent;
        rows.any |= up;
        if (rows.a & row) rows.a |= up;
        if (rows.b & row) rows.b |= up;
    }
    return rows;
}

// mask_pose with the rows that ask_steps found. A bone that turns with the body takes only its place from the two poses.
void mix_masked(const PoseRows a, const PoseRows b, const SkelMesh& reference, const BoneMask& mask, float child2,
                const BoneSet& wanted, const BodyRows& rows, float weight, const PoseRows into) {
    if (child2 <= kMaskNone) child2 = 0.f;
    const auto share = [&](size_t bone) { return bone < mask.weight.size() ? child2 * mask.weight[bone] : child2; };
    const bool turns = child2 > 0.f && a.pos != b.pos && !mask.body.empty();
    (turns ? wanted.without(mask.turned) : wanted).each([&](size_t bone) {
        const auto& rest = reference.bones[bone].ref;
        const float per = share(bone);
        if (per <= kMaskNone || per >= kMaskAll) {
            const auto& one = per <= kMaskNone ? a : b;
            return into.add(bone, one.place(bone, rest), one.turn(bone, rest), weight);
        }
        into.add(bone, between(a.place(bone, rest), b.place(bone, rest), per),
                      between(a.turn(bone, rest), b.turn(bone, rest), per), weight);
    });
    if (!rows.any) return;
    struct Turn { float x, y, z, w; };  // no start value
    Turn of_a[BoneMask::max_body], of_b[BoneMask::max_body], mixed[BoneMask::max_body];
    const auto get = [](const Turn& t) { return Quat{t.x, t.y, t.z, t.w}; };
    const auto put = [](Turn& t, const Quat& q) { t = {q.x, q.y, q.z, q.w}; };
    for (uint32_t left = rows.any; left; left &= left - 1) {
        const size_t i = size_t(__builtin_ctz(left));
        const uint32_t row = uint32_t(1) << i;
        const size_t bone = mask.body[i].bone;
        const int parent = mask.body[i].parent;
        const auto& rest = reference.bones[bone].ref;
        Quat x, y;
        if (rows.a & row) {
            x = a.turn(bone, rest);
            if (parent >= 0) x = times(get(of_a[parent]), x);
            put(of_a[i], x);
        }
        if (rows.b & row) {
            y = b.turn(bone, rest);
            if (parent >= 0) y = times(get(of_b[parent]), y);
            put(of_b[i], y);
        }
        const float per = child2 * (bone < mask.weight.size() ? mask.weight[bone] : 1.f);
        const Quat mix = per <= kMaskNone ? x : per >= kMaskAll ? y : between(x, y, per);
        put(mixed[i], mix);
        if (!wanted.has(bone) || !mask.turned.has(bone)) continue;
        const Vec3 at = per <= kMaskNone ? a.place(bone, rest) : per >= kMaskAll ? b.place(bone, rest)
                                         : between(a.place(bone, rest), b.place(bone, rest), per);
        if (parent < 0) {
            into.add(bone, at, mix, weight);
        } else {
            const auto& up = mixed[parent];
            into.add(bone, at, times({-up.x, -up.y, -up.z, up.w}, mix), weight);
        }
    }
}

// AimPose::apply for the bones of `asked`, with the rotation of a parent brought to length one once.
void mix_aim(const AimPose& aim, const AimLayout& layout, const SkelMesh& reference, const BoneSet& asked, const PoseRows pose,
             std::vector<BoneXform>& comp, std::vector<Quat>& turns) {
    const int column = aim.at[0] >= 0.f, row = aim.at[1] >= 0.f;
    const float across = column ? aim.at[0] : aim.at[0] + 1.f, up = row ? aim.at[1] : aim.at[1] + 1.f;
    struct Change { Quat rot; Vec3 pos; };
    const auto mix = [](const Change& a, const Change& b, float t) {
        const float s = 1.f - t;
        const float k = a.rot.x*b.rot.x + a.rot.y*b.rot.y + a.rot.z*b.rot.z + a.rot.w*b.rot.w < 0.f ? -s : s;
        return Change{{a.rot.x*k + b.rot.x*t, a.rot.y*k + b.rot.y*t, a.rot.z*k + b.rot.z*t, a.rot.w*k + b.rot.w*t},
                      {a.pos.x*s + b.pos.x*t, a.pos.y*s + b.pos.y*t, a.pos.z*s + b.pos.z*t}};
    };
    const int corners[] = {layout.pose[column][row], layout.pose[column + 1][row],
                           layout.pose[column][row + 1], layout.pose[column + 1][row + 1]};
    const auto& list = *aim.bones;
    if (comp.size() < list.size()) comp.resize(list.size());
    if (turns.size() < list.size()) turns.resize(list.size());
    for (size_t i = 0; i < list.size(); ++i) {
        const auto& entry = list[i];
        const size_t bone = entry.bone;
        if (!asked.has(bone)) continue;
        const auto& rest = reference.bones[bone].ref;
        BoneXform now{pose.turn(bone, rest), pose.place(bone, rest)};
        const BoneXform* parent = entry.parent >= 0 ? &comp[size_t(entry.parent)] : nullptr;
        const Quat& above = turns[parent ? size_t(entry.parent) : i];
        if (parent) {
            const Vec3 at = rotated(above, now.pos);
            now = {times(parent->rot, now.rot), {parent->pos.x + at.x, parent->pos.y + at.y, parent->pos.z + at.z}};
        }
        if (entry.poses) {
            const auto corner = [&](int which) {
                const uint8_t* from = entry.poses + corners[which];
                Change one;
                std::memcpy(&one.rot, from + layout.turn, sizeof one.rot);
                std::memcpy(&one.pos, from + layout.move, sizeof one.pos);
                return one;
            };
            const auto change = mix(mix(corner(0), corner(1), across), mix(corner(2), corner(3), across), up);
            if (change.rot.w * change.rot.w < 1.f) now.rot = unit(times(unit(change.rot), now.rot));
            now.pos = {now.pos.x + change.pos.x, now.pos.y + change.pos.y, now.pos.z + change.pos.z};
            Quat turn = now.rot;
            Vec3 at = now.pos;
            if (parent) {
                turn = times({-parent->rot.x, -parent->rot.y, -parent->rot.z, parent->rot.w}, now.rot);
                at = rotated({-above.x, -above.y, -above.z, above.w},
                             {at.x - parent->pos.x, at.y - parent->pos.y, at.z - parent->pos.z});
            }
            pose.pos[bone] = at;
            pose.rot[bone] = turn;
            pose.weight[bone] = 1.f;
        }
        comp[i] = now;
        turns[i] = unit(now.rot);
    }
}

// Which bones each step has to give. A mask passes a bone it takes whole to one
// side only, so the other side never samples it.
void ask_steps(const PosePlan& plan, const BoneSet& bones, PoseWork& work) {
    work.wanted.assign(size_t(plan.poses), {});
    work.steps.resize(plan.steps.size());
    work.wanted[0] = bones;
    work.rows.assign(pose_steps_slow ? 0 : plan.steps.size(), {});
    for (size_t s = plan.steps.size(); s-- > 0;) {
        const auto& step = plan.steps[s];
        auto& result = work.wanted[size_t(step.into)];
        auto& wanted = work.steps[s];
        wanted = result;
        switch (step.what) {
        case PosePlan::Do::Clip:
        case PosePlan::Do::Rest:
            break;
        case PosePlan::Do::Mask: {
            auto &a = work.wanted[size_t(step.a)], &b = work.wanted[size_t(step.b)];
            if (step.child2 != 0.f) b.add(wanted.without(step.mask->none));
            a.add(step.child2 == 1.f ? wanted.without(step.mask->all) : wanted);
            if (step.a != step.b && !step.mask->body.empty() && !pose_steps_slow) {
                const auto rows = work.rows[s] = body_rows(*step.mask, step.child2, wanted);
                for (uint32_t left = rows.any; left; left &= left - 1) {
                    const uint32_t row = left & -left;
                    const size_t bone = step.mask->body[size_t(__builtin_ctz(left))].bone;
                    if (rows.a & row) a.set(bone);
                    if (rows.b & row) b.set(bone);
                }
            } else if (step.a != step.b && !step.mask->body.empty()) {
                const BodyNeed need(*step.mask, step.child2, wanted);
                a.add(need.a);
                b.add(need.b);
            }
            break;
        }
        case PosePlan::Do::Aim: {
            auto from = wanted;
            const auto& list = *plan.aims[size_t(step.index)].bones;
            for (size_t i = list.size(); i-- > 0;)
                if (list[i].parent >= 0 && from.has(list[i].bone)) from.set(list[size_t(list[i].parent)].bone);
            work.wanted[size_t(step.a)] = from;
            break;
        }
        case PosePlan::Do::Blend:
            work.wanted[size_t(step.a)] = wanted;
            break;
        // Between the two, what the branch gives to this bone is thrown away.
        case PosePlan::Do::Bind:
            result.clear(size_t(step.index));
            break;
        case PosePlan::Do::Hide:
            if (step.link >= 0 && work.steps[size_t(step.link)].has(size_t(step.index))) result.set(size_t(step.index));
            break;
        }
    }
}
}  // namespace

void evaluate_pose(const PosePlan& plan, const BoneSet& bones, PoseWork& work, BoneXform* out) {
    ask_steps(plan, bones, work);
    const auto& reference = plan.reference->bones;
    while (work.poses.size() < size_t(plan.poses)) work.poses.push_back(std::make_unique<PoseAcc>());
    // A Bind can write a bone that ask_steps removed from its input.
    // Clear the contiguous weights once, including those bones, without
    // another walk of the steps. The first contribution overwrites both channels.
    for (size_t i = 0; i < size_t(plan.poses); ++i) {
        auto& pose = *work.poses[i];
        if (pose_steps_slow) {
            if (work.wanted[i].any() || !i) pose.reset(reference.size());
        } else if (pose.weight.size() < reference.size()) {
            pose.reset(reference.size());
        } else {
            std::fill_n(pose.weight.begin(), reference.size(), 0.f);
        }
    }
    for (size_t s = 0; s < plan.steps.size(); ++s) {
        const auto& step = plan.steps[s];
        const auto& wanted = work.steps[s];
        if (!wanted.any()) continue;
        auto& into = *work.poses[size_t(step.into)];
        const auto take = [&](PoseAcc& from) {  // the bones of another pose, as they are
            const PoseRows source(from), out_rows(into);
            wanted.each([&](size_t b) {
                const auto& rest = reference[b].ref;
                out_rows.add(b, source.place(b, rest), source.turn(b, rest), step.weight);
            });
        };
        switch (step.what) {
        case PosePlan::Do::Clip: {
            const auto& clip = plan.clips[size_t(step.index)];
            auto sampler = clip.sampler();
            const float (*legs)[4] = step.link < 0 ? nullptr :
                reinterpret_cast<const float (*)[4]>(plan.legs[size_t(step.link)].data());
            wanted.each([&](size_t b) {
                const auto x = clip.bone(b, sampler, legs);
                into.add_bone(b, x.pos, x.rot, step.weight);
            });
            break;
        }
        case PosePlan::Do::Rest:
            wanted.each([&](size_t b) { into.add_bone(b, reference[b].ref.pos, reference[b].ref.rot, step.weight); });
            break;
        case PosePlan::Do::Mask: {
            if (!pose_steps_slow) {
                mix_masked(*work.poses[size_t(step.a)], *work.poses[size_t(step.b)], *plan.reference, *step.mask, step.child2,
                           wanted, work.rows[s], step.weight, into);
                break;
            }
            mask_pose(*work.poses[size_t(step.a)], *work.poses[size_t(step.b)], *plan.reference, *step.mask, step.child2,
                      wanted, step.weight, into);
            break;
        }
        case PosePlan::Do::Aim: {
            auto& from = *work.poses[size_t(step.a)];
            if (!pose_steps_slow) mix_aim(plan.aims[size_t(step.index)], plan.aim_layout, *plan.reference,
                                          work.wanted[size_t(step.a)], from, work.aim, work.turns);
            else plan.aims[size_t(step.index)].apply(plan.aim_layout, *plan.reference, &work.wanted[size_t(step.a)], from, work.aim);
            if (!pose_steps_slow) {
                take(from);
                break;
            }
            wanted.each([&](size_t b) {
                const auto x = from.bone(b, reference[b].ref);
                into.add_bone(b, x.pos, x.rot, step.weight);
            });
            break;
        }
        case PosePlan::Do::Blend: {
            if (!pose_steps_slow) {
                take(*work.poses[size_t(step.a)]);
                break;
            }
            const auto& from = *work.poses[size_t(step.a)];
            wanted.each([&](size_t b) {
                const auto x = from.bone(b, reference[b].ref);
                into.add_bone(b, x.pos, x.rot, step.weight);
            });
            break;
        }
        case PosePlan::Do::Bind:
            if (wanted.has(size_t(step.index))) {
                const auto& x = reference[size_t(step.index)].ref;
                into.add_bone(size_t(step.index), x.pos, x.rot, step.weight);
            }
            break;
        case PosePlan::Do::Hide:
            break;
        }
    }
    const auto& result = *work.poses[0];
    const size_t root = size_t(plan.mesh->root_motion_bone);
    bones.each([&](size_t b) {
        out[b] = plan.discard_root && b == root ? reference[b].ref : result.bone(b, reference[b].ref);
        if (!b && plan.swings) plan.swing.apply(out[b], plan.comp_to_mesh);
    });
    apply_controls(plan.face, plan.shifts, plan.limbs, plan.turns, plan.arms, plan.look, *plan.mesh, &bones, out);
    for (const auto& foot : plan.feet)
        if (bones.has(foot.hand)) foot.apply(*plan.mesh, out);
}

void compose_pose(const SkelMesh& mesh, const std::vector<BoneXform>& local, std::vector<BoneXform>& out) {
    out.assign(local.size(), BoneXform{});
    for (size_t i = 0; i < local.size(); ++i) {
        const int parent = mesh.bones[i].parent;
        out[i] = parent >= 0 && size_t(parent) < i ? xform_mul(out[size_t(parent)], local[i]) : local[i];
    }
}

}  // namespace amr
