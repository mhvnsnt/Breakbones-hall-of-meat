#pragma once
// The pose of a skeleton as a list of operations. The tree writes the list once
// from its live nodes. Reading a bone then touches nothing but the list and
// decoded clips, so it can wait, stop at a few bones or run on another thread
// and still give the bytes of the moment the list was written.

#include <array>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "anim.h"
#include "skelmesh.h"
#include "vm.h"

namespace amr {

// Bones of one skeleton. A larger skeleton has no plan.
struct BoneSet {
    static constexpr size_t limit = 256;
    std::array<uint64_t, limit / 64> bits{};

    static BoneSet first(size_t count) {
        BoneSet all;
        for (size_t i = 0; i < all.bits.size() && count > i * 64; ++i)
            all.bits[i] = count - i * 64 >= 64 ? ~uint64_t(0) : (uint64_t(1) << (count - i * 64)) - 1;
        return all;
    }
    void set(size_t b) { bits[b / 64] |= uint64_t(1) << (b % 64); }
    void clear(size_t b) { bits[b / 64] &= ~(uint64_t(1) << (b % 64)); }
    bool has(size_t b) const { return (bits[b / 64] >> (b % 64)) & 1; }
    bool any() const { return (bits[0] | bits[1] | bits[2] | bits[3]) != 0; }
    size_t count() const {
        size_t n = 0;
        for (const uint64_t word : bits) n += size_t(__builtin_popcountll(word));
        return n;
    }
    void add(const BoneSet& other) {
        for (size_t i = 0; i < bits.size(); ++i) bits[i] |= other.bits[i];
    }
    BoneSet without(const BoneSet& other) const {
        BoneSet out;
        for (size_t i = 0; i < bits.size(); ++i) out.bits[i] = bits[i] & ~other.bits[i];
        return out;
    }
    template<class F> void each(F&& f) const {
        for (size_t i = 0; i < bits.size(); ++i)
            for (uint64_t left = bits[i]; left; left &= left - 1) f(i * 64 + size_t(__builtin_ctzll(left)));
    }
};

// One PC clip can animate a pawn and the weapon attached to it. Decode the
// keys once, but only use each track map with the skeleton it was built for.
struct SeqBinding {
    explicit SeqBinding(const AnimSequence& source) : seq(source) {}
    const AnimSequence& seq;
    std::vector<std::vector<int>> tracks_of_bone;  // mesh bone -> track indices
    std::vector<int> bone_track_offsets;           // bone -> range in bone_tracks
    std::vector<int> bone_tracks;                  // flattened tracks_of_bone
    mutable float stretch = -1.f;  // summed positive excursions beyond local bind lengths
    mutable float root_reach = 0.f;
    mutable float limb_stretch = 0.f;  // the same sum over the limbs of `limb_bodies` alone
    mutable uint32_t limb_bodies = 0;
    float root_travel = 0.0f;  // net horizontal root motion over one loop (uu)
    bool every_weapon = false;  // TdAnimSet.bIsCommonAnimSet of its set
};

// --- pose accumulation ------------------------------------------------------
struct PoseAcc {
    std::vector<Vec3> pos;
    std::vector<Quat> rot;
    std::vector<float> weight;
    // Accumulate in first contribution order. A pointer sort can change
    // rounding in the sum of leaf weights across identical replays.
    std::vector<std::pair<Object*, float>> leaves;
    float& leaf(Object* node) {
        for (auto& entry : leaves) if (entry.first == node) return entry.second;
        return leaves.emplace_back(node, 0.f).second;
    }
    // Root motion of the leaves that extract it, weighted; UAnimNodeBlendBase
    // normalises over those children only.
    Vec3 root_delta{0, 0, 0};
    float root_yaw = 0.0f;
    float root_weight = 0.0f;

    void reset(size_t bones) {
        // add_bone overwrites both channels on the first contribution.
        pos.resize(bones);
        rot.resize(bones);
        weight.assign(bones, 0.0f);
        leaves.clear();
        root_delta = Vec3{0, 0, 0};
        root_yaw = 0.0f;
        root_weight = 0.0f;
    }
    void add_root(const Vec3& delta, float yaw, float w) {
        if (w <= 0.0f) return;
        root_delta.x += delta.x * w;
        root_delta.y += delta.y * w;
        root_delta.z += delta.z * w;
        root_yaw += yaw * w;
        root_weight += w;
    }
    void add_bone(size_t b, const Vec3& p, const Quat& q, float w) {
        if (w <= 0.0f) return;
        if (weight[b] <= 0.0f) {
            pos[b] = Vec3{p.x * w, p.y * w, p.z * w};
            rot[b] = Quat{q.x * w, q.y * w, q.z * w, q.w * w};
        } else {
            pos[b].x += p.x * w;
            pos[b].y += p.y * w;
            pos[b].z += p.z * w;
            Quat qq = q;
            const float dot = rot[b].x * qq.x + rot[b].y * qq.y + rot[b].z * qq.z +
                              rot[b].w * qq.w;
            if (dot < 0.0f) qq = Quat{-qq.x, -qq.y, -qq.z, -qq.w};
            rot[b].x += qq.x * w;
            rot[b].y += qq.y * w;
            rot[b].z += qq.z * w;
            rot[b].w += qq.w * w;
        }
        weight[b] += w;
    }
    BoneXform bone(size_t b, const BoneXform& fallback) const {
        if (weight[b] <= 1e-6f) return fallback;
        BoneXform x;
        x.pos = weight[b] == 1.f ? pos[b] :
            Vec3{pos[b].x / weight[b], pos[b].y / weight[b], pos[b].z / weight[b]};
        Quat q{rot[b].x, rot[b].y, rot[b].z, rot[b].w};
        x.rot = quat_normalize(q);
        return x;
    }
};

// Channels in a clip usually share a frame count. Keep the last multi-key
// interval for just this leaf. Static channels don't displace it, and mixed
// counts, wrapped endpoints and one-shots still use anim_keys unchanged.
struct PoseSampler {
    float time, length;
    bool looping, pc;
    size_t count = 0;
    AnimKeys interval{};

    AnimKeys keys(size_t n) {
        if (n < 2) return {};
        if (count != n) {
            count = n;
            interval = anim_keys(n, time, length, looping, pc);
        }
        return interval;
    }

    void sample(const AnimTrack& track, size_t bone, BoneXform& x) {
        if (!track.pos.empty()) {
            const auto k = keys(track.pos.size());
            const auto a = track.pos[k.first], b = track.pos[k.second];
            x.pos = {a.x + (b.x - a.x) * k.fraction, a.y + (b.y - a.y) * k.fraction,
                     a.z + (b.z - a.z) * k.fraction};
        }
        if (!track.rot.empty()) {
            const auto k = keys(track.rot.size());
            const auto q = anim_rotation(track.rot[k.first], track.rot[k.second], k.fraction, pc);
            x.rot = pc && bone == 0 ? q : Quat{-q.x, -q.y, -q.z, q.w};
        }
    }
};

// One clip at one time on one skeleton: a UAnimNodeSequence without its node.
// UTdAnimNodePoseOffset::vf_198 012104E0. What the pose of a weapon changes in
// a clip made for all the weapons, bone by bone. The turn is in the space of the bone: the PC works on the
// stored keys, whose rotation is the opposite of the bone's, and turns those in the space of the parent.
struct PoseOffset {
    struct Row { Quat turn; Vec3 move; };
    std::vector<int16_t> row;  // of each bone, -1 for a bone that stays
    std::vector<Row> rows;
    float stretch = 0.f;       // how much further it can put a bone
    void apply(size_t bone, BoneXform& x) const {
        if (bone >= row.size() || row[bone] < 0) return;
        const Row& r = rows[size_t(row[bone])];
        x.rot = quat_normalize(quat_mul(x.rot, r.turn));
        x.pos = {x.pos.x + r.move.x, x.pos.y + r.move.y, x.pos.z + r.move.z};
    }
};

// Three settings of a clip node about the first bone, for a clip whose root is somewhere in the level
// (UAnimNodeSequence::GetAnimationPose 0x00d05080).
struct RootRules {
    bool from_first = false;  // bIgnoreRootOffset: its place, less the place of the first frame
    bool no_turn = false, no_place = false;  // bZeroRootRotation, bZeroRootTranslation
    void finish(BoneXform& x) const {
        if (no_turn) x.rot = {};
        if (no_place) x.pos = {};
    }
};

struct ClipPose {
    const SeqBinding* clip = nullptr;
    std::shared_ptr<const PoseOffset> offset;
    int copy_from = -1, copy_to = -1;  // the camera bone follows the eyes
    const SkelMesh* mesh = nullptr;
    const SkelMesh* reference = nullptr;  // the bind pose, of the head for some policemen
    float time = 0.f, length = 0.f;
    bool looping = false;
    bool still = false;       // the root keeps its first rotation: it is discarded, or turns the actor
    uint8_t options[3]{};     // RootBoneOption
    RootRules rules;
    Quat mesh_to_comp, comp_to_mesh;

    BoneXform root_at(float t) const;
    // `legs` places the hips of a policeman whose legs turn away from his body.
    BoneXform bone(size_t b, PoseSampler& sampler, const float (*legs)[4]) const;
    BoneXform clip_bone(size_t b, PoseSampler& sampler, const float (*legs)[4]) const;
    PoseSampler sampler() const { return {time, length, looping, clip->seq.pc_keys}; }
};

// A bone of an aim profile, or an ancestor of one. Parents come first.
struct AimBone {
    uint16_t bone;
    int16_t parent;       // index in the same list
    const uint8_t* poses; // AimComponent of the profile, null for an ancestor
};
struct AimLayout {
    int pose[3][3] = {};  // left to right, down to up
    int turn = 0, move = 0;
};
// UAnimNodeAimOffset::GetBoneAtoms 00CFA8B0. Its profile holds nine poses, as
// changes of each bone in the space of the component. The four around the aim
// are mixed over the pose of the child. `wanted` limits the work, null for all.
struct AimPose {
    float at[2] = {};
    float stretch = 0.f;  // how much further it can put a bone
    std::shared_ptr<const std::vector<AimBone>> bones;
    void apply(const AimLayout& layout, const SkelMesh& reference, const BoneSet* wanted, PoseAcc& pose,
               std::vector<BoneXform>& comp) const;
};

// Child2PerBoneWeight, and the bones where it is exactly 0 or 1.
struct BoneMask {
    static constexpr size_t max_body = 32;
    struct BodyBone { uint16_t bone; int16_t parent; };  // parent: index in the same list
    std::vector<float> weight;
    BoneSet none, all;
    // LocalToCompReqBones of the PC: the bones around the edge of the mask and
    // their ancestors, parents first. Their rotation is mixed in the space of
    // the component. Empty when the node mixes every bone against its parent.
    std::vector<BodyBone> body;
    BoneSet turned;  // of these, the ones where it makes a difference
    // The bones of `weight` that are exactly 0 or 1.
    void sort_bones();
    // 00CF56F0: 1 for the first bones of the branches and all that hangs from them, 0 for the rest. With `below` only what
    // hangs from the first bones. Returns the list for set_body.
    std::vector<uint8_t> set_branches(const std::vector<int>& first, bool below, const SkelMesh& mesh);
    // False if the list does not fit the skeleton: it then stays empty.
    bool set_body(const std::vector<uint8_t>& bones, const SkelMesh& mesh);
};
BoneXform mask_bone(const PoseAcc& a, const PoseAcc& b, size_t bone, const BoneXform& reference, float child2,
                    const std::vector<float>& weight, bool pc);
// UAnimNodeBlendPerBone::GetBoneAtoms 00CF8D40: adds the mix of two poses.
void mask_pose(const PoseAcc& a, const PoseAcc& b, const SkelMesh& reference, const BoneMask& mask, float child2,
               const BoneSet& wanted, float weight, PoseAcc& into);

// SwingControl and RootControl of AT_C1P, both on the first bone.
struct SwingPose {
    float strength = 0.f, grip = 0.f;  // 0 for none
    Rot3 turn{}, component{};
    Vec3 shift{}, grip_shift{};
    void apply(BoneXform& bone, const Quat& comp_to_mesh) const;
};

// A control that turns one bone in its own space, after the clips and the swing.
struct BoneTurn {
    size_t bone;
    Quat turn;
    float strength;
    void apply(BoneXform& bone) const;
};

// A control that moves a bone, in its own space or in the space of its component.
struct BoneShift {
    size_t bone;
    Vec3 shift;
    bool own_space;
    float strength;
    void apply(const SkelMesh& mesh, BoneXform* local) const;
};

// An arm of Faith and what it holds follow her view: turned along the axes of the mesh, then moved.
struct BoneAim {
    size_t bone;
    Quat turn;
    Vec3 shift;
    float strength;
    void apply(const SkelMesh& mesh, BoneXform* local) const;
};

// A control that puts a hand somewhere: the recoil, the grip of the left hand, the hands on a ledge or on a wall. The two
// bones above the hand turn to reach that place.
struct LimbPull {
    size_t arm = 0, forearm = 0, hand = 0;
    int from = -1;     // the bone in whose space `place` is; -1: the space of the component
    Vec3 place{};
    Vec3 elbow{};      // the side of the bend
    bool elbow_on_arm = true;  // in the space of the forearm, otherwise of the component
    float strength = 0.f;
    bool from_hand = false, joint_flipped = false;  // the axis of the bones and of the bend, turned around
    bool keeps_roll = false;   // the upper arm keeps its roll
    bool takes_turn = false;   // the hand turns like `from`
    bool before_springs = false;
    bool along_y = false;      // the bones are along Y and bend around X, as a leg, not along X around Y
    // Of a foot: the bones may stay where they are, and the foot may turn to the ground.
    bool bends = true, turns = false;
    Quat turn;
    void apply(const SkelMesh& mesh, BoneXform* local) const;
};

// HeadOffsetPitch and HeadOffsetYaw of a policeman (GOG 012275B0). His head turns to what he looks at, less what the clip
// already turns it from his chest.
struct HeadTurn {
    size_t head = 0, chest = 0;     // no head: nothing turns
    Quat to_world;                  // from the space of the bones
    int32_t pitch = 0, yaw = 0;     // wanted, seen from the chest
    int32_t least = 0, most = 0;    // of the yaw
    float pitch_strength = 0.f, yaw_strength = 0.f;
    // How far up he looks against his head, before the head turns: -1 to 1 (GOG 0122775B).
    float lift(const SkelMesh& mesh, const BoneXform* local, size_t eye, Vec3 target) const;
    void apply(const SkelMesh& mesh, BoneXform* local) const;
};
// The lids follow the eyes and blink (GOG 012270A0, 01226E10, 01226630).
struct Lids {
    float rise[2] = {}, fall[2] = {}, closed[2] = {};  // upper, lower
    float shut = 0.f, shut_before = 0.f;               // now and before: 0 open, 1 closed
    // The next tick. Closed lids stay where they closed.
    void blink(float next) {
        if (next < 1.f || shut < 1.f) shut_before = shut;
        shut = next;
    }
    // Where a lid goes, in units of its bone.
    float place(bool lower, float lift) const;
};
struct LidMove {
    size_t bone;
    bool lower;
    float side, strength;  // the lids of the right eye of some heads move the other way
};

// UTdSkelControlLookAt (GOG 00D13920, 01221B80): an eye turns to a place, up to `reach` radians from where it looks at rest.
struct EyeTurn {
    size_t bone;
    Vec3 target, up;                // the place and the up of the world, in the space of the bones
    Vec3 rest_tweak;
    float reach, strength;
    bool level, axis_flipped, up_flipped;
    void apply(const SkelMesh& mesh, BoneXform* local) const;
};
// What TdHeadFocusHandler.Tick finds: the angles of the head from the chest, the limits of its yaw, what the eyes look at.
struct HeadAim {
    int32_t pitch = 0, yaw = 0, least = 0, most = 0;
    Vec3 target{};
    Lids lids;
    // The last pose somebody saw: the chest turned from the body, the eyes above its place.
    int32_t chest_turn = 0;
    float eye_height = 0.f;
    bool measured = false;
};
struct HeadLook {
    HeadTurn head;
    std::vector<EyeTurn> eyes;
    std::vector<LidMove> lid_moves;  // with the head only: they are measured from it
    Lids lids;
    size_t eye_joint = 0;
    mutable BoneXform unturned;      // the head before its turn, for lids that are asked for after it
    Vec3 target{};                   // in the space of the bones
    void clear() { head.head = 0, eyes.clear(), lid_moves.clear(); }
};

// A plan can wait while a level leaves. animtree_remove_level reads it before that only if it points at
// something that goes: a new pointer here has to be known to `names_departing` there.
// What the clip of a face does to one bone, after the clips of the body and before the controls.
struct FaceMove {
    size_t bone = 0;
    Quat turn;
    Vec3 shift{};
    void apply(BoneXform& local) const {
        if (turn.w * turn.w < 1.f) local.rot = pc_multiply(turn, local.rot);
        local.pos = {local.pos.x + shift.x, local.pos.y + shift.y, local.pos.z + shift.z};
    }
};

struct PosePlan {
    enum class Do : uint8_t { Clip, Rest, Mask, Aim, Hide, Bind, Blend };  // Rest: the reference pose
    struct Step {
        Do what;
        int16_t into = 0;         // accumulator that receives the result
        int16_t a = 0, b = 0;     // accumulators it reads
        int16_t index = 0;        // clip, aim or bone
        int16_t link = -1;        // clip: its leg matrix. Hide: its Bind
        float weight = 0.f, child2 = 0.f;
        const BoneMask* mask = nullptr;
    };
    std::vector<Step> steps;
    std::vector<ClipPose> clips;
    std::vector<AimPose> aims;
    std::vector<std::array<float, 16>> legs;
    AimLayout aim_layout;
    int poses = 0;            // accumulators, the result is the first
    const SkelMesh* mesh = nullptr;
    const SkelMesh* reference = nullptr;
    bool discard_root = false;
    bool swings = false;
    SwingPose swing;
    std::vector<FaceMove> face;
    std::vector<BoneShift> shifts;
    std::vector<LimbPull> limbs;  // in the order of the tree
    std::vector<LimbPull> feet;   // on the ground, found from the pose without them
    std::vector<BoneTurn> turns;
    std::vector<BoneAim> arms;
    HeadLook look;            // last: the chest and its springs come before
    Quat comp_to_mesh;

    void clear();
};

// Working memory of one thread that evaluates plans.
// The rotations that a mask needs in the space of the component, by their place in `BoneMask::body`.
struct BodyRows {
    uint32_t any = 0, a = 0, b = 0;
};
struct PoseWork {
    std::vector<std::unique_ptr<PoseAcc>> poses;
    std::vector<BoneSet> wanted;   // of each accumulator
    std::vector<BoneSet> steps;    // of each step
    std::vector<BodyRows> rows;    // of each step
    std::vector<BoneXform> aim;
    std::vector<Quat> turns;       // of `aim`, each of length one
};
// A/B control: the steps as before docs/engine/perf-pose-steps.md. pose_steps_slow.flag, ME_POSE_STEPS_SLOW
extern bool pose_steps_slow;

// The face, then the controls of a pose, in the order of the tree (0x00d23f8d). Null `bones` for all of them.
void apply_controls(const std::vector<FaceMove>& face, const std::vector<BoneShift>& shifts, const std::vector<LimbPull>& limbs, const std::vector<BoneTurn>& turns,
                    const std::vector<BoneAim>& arms,
                    const HeadLook& look, const SkelMesh& mesh, const BoneSet* bones, BoneXform* local);
// Writes the local transforms of `bones` to `out`, indexed by bone.
void evaluate_pose(const PosePlan& plan, const BoneSet& bones, PoseWork& work, BoneXform* out);

// From local transforms, in the order of the bones, to the space of the component.
void compose_pose(const SkelMesh& mesh, const std::vector<BoneXform>& local, std::vector<BoneXform>& out);

// A plan points at clips, skeletons, masks and aim profiles that belong to the
// game thread. Whoever keeps a copy of a plan is a reader. The game thread
// settles the readers before it frees any of them: afterwards no copy is used.
// Made, settled and destroyed on the game thread.
class PlanReader {
public:
    PlanReader();
    PlanReader(const PlanReader&) = delete;
    PlanReader& operator=(const PlanReader&) = delete;
    static void settle_all();

protected:
    virtual ~PlanReader();
    virtual void settle() = 0;
};

}  // namespace amr
