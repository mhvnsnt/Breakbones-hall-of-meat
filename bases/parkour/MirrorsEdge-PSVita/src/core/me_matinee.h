#pragma once

#include <map>
#include <string>
#include <vector>

#include "anim.h"
#include "pose_plan.h"

namespace amr {
class World;

// A named connector may drive several skeletal actors. Keep a single primary
// for director cuts, audio and events, and per-actor pose/movement channels.
using MeGroupActors = std::map<std::string, std::vector<Object*>>;
MeGroupActors me_group_actors(Object* op);
Object* me_bone_parent(Object* actor);
// USkeletalMeshComponent::UpdateTransform 0x00d1d770: what hangs on a bone of this component goes where the bone is, and
// what hangs on that goes with it. `attached` is the Attached list of the owner. Null component: any of its components.
bool me_place_on_bone(World& world, Object* child, const Object* component);
// After something else put this pawn from `from` to where it is now in one move: its touches begin and end (movement.cpp).
void pawn_was_carried(World& world, Object* pawn, const Vec3& from);
void me_place_attached(World& world, const ScriptArray& attached, const Object* component, int depth = 0);
Object* me_cast_mesh(Object* component);
bool me_first_person_rig(const Object* mesh);
Object* me_matinee_clip(Object* group, Name name, const Object* mesh);
bool me_transparent_rig(Object* component, size_t material_count);

// Clamp empty or over-trimmed ranges to a single non-looping pose.
float me_clip_time(float first, float last, float elapsed, bool reverse, bool& looping);

// The events of a clip: steps, breath, cloth, blows.
struct MeClipEvents {
    float length = 0;
    std::vector<std::pair<float, Object*>> list;
    // What UAnimNodeSequence.SetPosition calls between two places of its clock (GOG 00D04500, 00D02990).
    void between(float now, float to, bool looping, std::vector<int>& out) const;
};
// One clip of a scene, and what it calls between two times of that scene (GOG 00E50E20).
struct MeSceneClip {
    float start = 0, first = 0, trim = 0, rate = 1;
    bool looping = false, reverse = false;
    void between(const MeClipEvents& events, float from, float to, std::vector<int>& out) const;
};

// The rig and its rider can reference the same sequence with different
// skeletons. Decode only once while the package still owns the native data.
const AnimSequence* animtree_cached_sequence(Linker&, Object* clip, std::string& error);

// Placed SkeletalMeshActors use AnimControl tracks, one at a time. The slot of a stand-in takes the weight of its track. A
// route's displacement between rooftops lives on the root bone.
class MeMatineeActor {
public:
    // A transparent socket carrier still needs a pose for SetBase, but never a draw row.
    bool pose_only() const { return pose_only_; }
    bool prepare(World& world, Object* actor, Object* component,
                 const std::vector<Object*>& tracks, std::string& error);
    void update(World& world);

    Object* component() const { return component_; }
    const std::string& level() const { return level_; }
    const SkelMesh& mesh() const { return mesh_; }
    const std::vector<BoneXform>& local_pose() const { return pose_; }
    const AnimSequence* sequence() const { return sequence_; }
    float time() const { return time_; }
    bool looping() const { return looping_; }
    int bone_index(Name name) const;
    bool mesh_matrix(World& world, Mat4& result) const;
    bool bone_transform(World& world, Name name, int space, BoneXform& out) const;

private:
    friend class MeMatineeCast;
    void place_children(World& world) const;
    void pose_body(World& world);
    struct Key {
        const AnimSequence* sequence = nullptr;
        std::vector<int> bone_tracks;
        float start = 0, first = 0, last = 0, rate = 1;
        bool looping = false, reverse = false;
        float trim = 0;
        Name name;
        MeClipEvents events, body_events;  // of the clip here, and of the one of her whole body
    };
    void play_events(World& world, Object* track, float from, float to, Object* pawn) const;
    static const Key& key_at(const std::vector<Key>& keys, float position);
    static float clock(const Key& key, float position, bool& looping);
    bool prepare_track(Linker& lk, Object* track, const std::vector<Object*>& channels, std::string& error);
    bool pose_only_ = false;
    Object* component_ = nullptr;
    std::string level_;
    const Object* mesh_asset_ = nullptr;
    SkelMesh mesh_;
    std::vector<Name> bone_names_;
    std::map<Object*, std::vector<Key>> tracks_;
    std::vector<Object*> weighted_;  // the tracks that play in a slot of a SkeletalMeshActorMAT
    std::vector<BoneXform> pose_;
    std::vector<std::pair<size_t, BoneXform>> under_face_;  // these bones without the clip of the face
    std::vector<Object*> bone_children_;
    Property* attached_ = nullptr;
    RootRules rules_;  // of its clip node
    const AnimSequence* sequence_ = nullptr;
    float time_ = 0;
    bool looping_ = false;
};

// Keep the visible runner and the short cinematic's hidden attachment
// skeleton in the same coordinate system as the renderer and Kismet.
class MeMatineeCast {
public:
    bool prepare(World& world, std::string& error);
    bool prepare_level(World& world, const std::string& name, std::string& error);
    // The clips of `track` that prepare_level will read for `actor`, for a decode ahead of it. `tracks` are all of
    // that actor. One clip too many or too few is no error.
    static std::vector<Object*> clips(Object* actor, Object* track, const std::vector<Object*>& tracks);
    void drop(const std::string& name);
    void update(World& world);
    // The scene went on from one time to another without a jump: the events of the clips in between.
    void play_events(World& world, Object* actor, Object* track, float from, float to);
    const MeMatineeActor* find(Object* component) const;
    const SkelMesh* bind_mesh(const Object* asset) const;
    const MeMatineeActor* celeste() const { return celeste_; }
    void begin_player(Object* rig, Object* pawn);
    void end_player();
    // The scene is at a new time: her own body, arms and all, shows the clip of her track (GOG 00E50E20, 00E501A0).
    void pose_player(World& world, Object* actor, Object* track, float time);
    // The pawn that plays the clip of this rig, until her body is given back.
    Object* player_of(Object* rig) const;
    const MeMatineeActor* player_track(Object* mesh) const {
        return mesh == player_mesh_ ? player_track_ : nullptr;
    }

private:
    std::map<Object*, MeMatineeActor> actors_;
    std::vector<MeMatineeActor*> cast_order_, placement_order_;
    const MeMatineeActor* celeste_ = nullptr;
    const MeMatineeActor* player_track_ = nullptr;
    Object* player_mesh_ = nullptr;
};
}  // namespace amr
