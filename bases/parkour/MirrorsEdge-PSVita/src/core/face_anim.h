#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "linker.h"
#include "object_set.h"
#include "pose_plan.h"

namespace amr {
class World;

// The faces of the story figures (FaceFX). docs/engine/rule-face-clips.md
// An asset holds the bones of a face, what each pose does to them, and how the curves of a clip lead to the poses.
struct FaceRig {
    struct Pose {
        uint16_t node = 0;
        Vec3 shift{};       // at full weight
        float turn[4]{};    // w, x, y, z as in the file
    };
    struct Bone {
        std::string name;
        Vec3 place{};
        float rest[4]{}, undo[4]{};
        uint32_t first = 0, count = 0;  // of its poses
    };
    struct Link {
        uint16_t node = 0;
        bool negative = false;  // else scale * value + offset
        float scale = 1.f, offset = 0.f;
    };
    struct Node {
        std::string name;
        bool product = false;  // of its links, else their sum
        float least = 0.f, most = 0.f;
        uint32_t first = 0, count = 0;  // of its links, which all point to nodes before it
    };
    std::vector<Bone> bones;
    std::vector<Pose> poses;
    std::vector<Node> nodes;
    std::vector<Link> links;
    int find(const std::string& node) const;
};

struct FaceKey { float time, value, in, out; };

struct FaceClip {
    struct Curve { std::string node; uint32_t first = 0, count = 0; };
    std::string name;
    std::vector<Curve> curves;
    std::vector<FaceKey> keys;
    float start = 0.f, end = 0.f;
    int sound = -1;  // in ReferencedSoundCues of the set
};

struct FaceClips {
    std::string group;
    std::vector<FaceClip> clips;
    const FaceClip* find(const std::string& name) const;
};

// `data` is the array of bytes that follows the properties of the asset. False with the reason for a layout or a function
// that no clip of the game uses.
bool read_face_rig(const uint8_t* data, size_t size, FaceRig& out, std::string& error);
bool read_face_clips(const uint8_t* data, size_t size, FaceClips& out, std::string& error);

// 0x013bbdc0
float face_curve(const FaceKey* keys, size_t count, float time);
// 0x013bdae0. `value` holds what the curves give, one number for each node, and receives the weight of each node.
void face_graph(const FaceRig& rig, std::vector<float>& value);

// The second half of 0x00d21f00 with FXBM_Additive, the default of the class, which no package changes.
FaceMove face_move(const FaceRig& rig, const FaceRig::Bone& bone, const std::vector<float>& weight);

// The clock of a clip, 0x013ab300.
class FaceClock {
public:
    void play(const FaceClip* clip) { *this = {}, clip_ = clip; }
    void stop() { *this = {}; }
    const FaceClip* clip() const { return clip_; }
    // The place in the clip at this time of the world. After its last place the clip is over, and that place still shows.
    float tick(double now);

private:
    const FaceClip* clip_ = nullptr;
    bool started_ = false;
    double start_ = 0.0;
    float lead_ = 0.f;  // a clip may begin before zero
};

// The faces of one linker. All pointers leave with their level.
class MeFaces {
public:
    // Reads the assets and the sets of clips among these exports while their package is open.
    void keep(Linker& linker, const std::vector<Object*>& exports);
    bool keep(Linker& linker, const std::vector<Object*>& exports, size_t& cursor,
              const std::function<bool(const char*)>& expired);
    void mount(Object* rig, Object* set);
    size_t kept() const { return rigs_.size() + sets_.size(); }
    // USkeletalMeshComponent::PlayFaceFXAnim 0x00d1f670. A clip that is not there ends the one that plays.
    bool play(Object* component, Object* set, const std::string& clip, const std::string& group);
    void stop(Object* component) { faces_.erase(component); }
    void rest() { faces_.clear(); }  // a restart from a checkpoint
    bool playing(Object* component) const;
    // What the face of this component does now. Null while it rests.
    const std::vector<FaceMove>* moves(World& world, Object* component, const SkelMesh& mesh);
    // Null with the reason for an asset that cannot be read. TdGame has two in an older layout, which no clip fits.
    const FaceRig* rig_of(Object* asset, std::string* error = nullptr);
    void remove(const ObjectSet& gone);
    void remove(const Object* actor);

private:
    struct Rig {
        std::shared_ptr<const FaceRig> rig;
        std::string error;
        std::vector<std::shared_ptr<const FaceClips>> mounted;  // one for each name of a group
    };
    struct Face {
        Object* owner = nullptr;
        Object* mesh = nullptr;
        std::shared_ptr<const FaceRig> rig;
        std::shared_ptr<const FaceClips> clips;
        FaceClock clock;
        const SkelMesh* bound = nullptr;
        std::vector<int> bones, nodes;  // of the skeleton for each bone of the rig, of the rig for each curve
        std::vector<float> weights;
        std::vector<FaceMove> moves;
        float shown = -1.f;
    };
    Rig* rig(Object* asset);
    std::shared_ptr<const FaceClips> clips(Object* set);
    std::map<const Object*, Rig> rigs_;
    std::map<const Object*, std::shared_ptr<const FaceClips>> sets_;
    std::map<const Object*, Face> faces_;
};

MeFaces& animtree_faces(Linker& linker);

// A/B control: faces as before, still but for eyes and lids. faces_still.flag, ME_FACES_STILL
extern bool faces_still;
}  // namespace amr
