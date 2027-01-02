#include "vita/w1_meeting.h"
#include "core/particle_source.h" // typed, non-interning cooked property reads

#include <algorithm>
#include <cmath>

namespace amr::vita {
namespace {

bool valid_clip(const AliceAnim& clip, size_t count) {
    if (clip.name.empty() || clip.tracks.empty() || !(clip.duration > 0)) return false;
    for (const auto& track : clip.tracks)
        if (track.bone >= count) return false;
    return true;
}

struct Layer {
    const AliceAnim* clip = nullptr;
    float time = 0, weight = 0;
};

struct Part {
    Object* move = nullptr;
    bool visible = false;
    Layer primary, overlay;
};

// These tracks use absolute positions, normal playback and two visibility
// actions. Read the actual times, offsets and weights even after a seek.
void sample_part(const Matinee& m, Object* group, float t, const AliceAnim& first,
                 const AliceAnim& second, Part& part) {
    const auto tracks = apt::property(group, "InterpTracks");
    for (int j = 0; j < tracks.array().num; ++j) {
        auto* track = tracks.element(j).object();
        if (!track || apt::property(track, "bDisableTrack").flag()) continue;
        if (apt::is_a(track, "InterpTrackMove")) {
            part.move = track;
        } else if (apt::is_a(track, "InterpTrackVisibility")) {
            const auto keys = apt::property(track, "VisibilityTrack");
            for (int k = 0; k < keys.array().num; ++k) {
                const auto key = keys.element(k);
                if (key.field("Time").as<float>(PropKind::Float, INFINITY) > t) break;
                part.visible = key.field("Action").as<uint8_t>(PropKind::Byte) == 1;
            }
        } else if (apt::is_a(track, "InterpTrackAnimControl")) {
            const auto keys = apt::property(track, "AnimSeqs");
            for (int k = keys.array().num; k > 0; --k) {
                const auto key = keys.element(k - 1);
                const float start = key.field("StartTime").as<float>(PropKind::Float, INFINITY);
                if (start > t) continue;
                const auto id = key.field("AnimSeqName").as<Name>(PropKind::Name);
                const AliceAnim* clip = nullptr;
                if (id.index == names().find(first.name)) clip = &first;
                if (id.index == names().find(second.name)) clip = &second;
                if (!clip || id.number != 0) break;
                const float time = key.field("AnimStartOffset").as<float>(PropKind::Float) +
                    (t - start) * key.field("AnimPlayRate").as<float>(PropKind::Float, 1.f);
                const float weight = m.eval_float_curve(track, "FloatTrack", t);
                if (std::isfinite(time) && weight > 0.f) {
                    Layer& layer = part.primary.clip ? part.overlay : part.primary;
                    layer = {clip, time, std::min(1.f, weight)};
                }
                break;
            }
        }
    }
}

void sample_pose(const Matinee& m, const Part& part, float t, float height, const AliceMesh& mesh,
                 Mat4* matrix, std::vector<BoneXform>* pose, std::vector<BoneXform>* scratch) {
    if (!part.move || !part.visible || !part.primary.clip) return;
    auto loc = m.eval_vector_curve(part.move, "PosTrack", t);
    const auto degrees = m.eval_vector_curve(part.move, "EulerTrack", t);
    if (!std::isfinite(loc.x) || !std::isfinite(loc.y) || !std::isfinite(loc.z) ||
        !std::isfinite(degrees.z) || (loc.x == 0.f && loc.y == 0.f && loc.z == 0.f)) return;
    loc.z -= height;
    *matrix = alice_actor_matrix(loc, int(std::lround(degrees.z * (65536. / 360.))));
    meeting_pose(mesh, *part.primary.clip, part.primary.time, part.overlay.clip,
                 part.overlay.time, part.overlay.weight, pose, scratch);
}

} // namespace

bool MeetingClips::load(const std::string& path, AliceMesh* cat, AliceMesh* head, std::string* error) {
    if (!load_alice_mesh(path + "/cat.vsk", cat, error) ||
        !load_alice_mesh(path + "/head.vsk", head, error) ||
        !load_alice_anim(path + "/cat_talk.van", &talk, error) ||
        !load_alice_anim(path + "/cat_idle.van", &idle, error) ||
        !load_alice_anim(path + "/alice_meet.van", &meet, error) ||
        !load_alice_anim(path + "/alice_walk.van", &walk, error)) return false;
    // Head and body are separate draws using the same parent order.
    *error = "incompatible meeting skeletons or clips";
    if (cat->bones.empty() || cat->bones.size() != head->bones.size() ||
        !valid_clip(talk, cat->bones.size()) || !valid_clip(idle, cat->bones.size())) return false;
    for (size_t i = 0; i < cat->bones.size(); ++i)
        if (!same_name(cat->bones[i].name, head->bones[i].name) ||
            cat->bones[i].parent != head->bones[i].parent) return false;
    error->clear();
    return true;
}

void meeting_pose(const AliceMesh& mesh, const AliceAnim& first, float time,
                  const AliceAnim* overlay, float overlay_time, float weight,
                  std::vector<BoneXform>* pose, std::vector<BoneXform>* scratch) {
    alice_pose(mesh, first, time, false, false, pose);
    if (overlay && weight > 0.f) {
        alice_pose(mesh, *overlay, overlay_time, false, false, scratch);
        for (size_t i = 0; i < pose->size(); ++i) {
            auto& a = (*pose)[i];
            const auto& b = (*scratch)[i];
            a.rot = quat_slerp(a.rot, b.rot, weight);
            a.pos.x += (b.pos.x - a.pos.x) * weight;
            a.pos.y += (b.pos.y - a.pos.y) * weight;
            a.pos.z += (b.pos.z - a.pos.z) * weight;
        }
    }
    for (size_t i = 0; i < pose->size(); ++i) {
        const int parent = mesh.bones[i].parent;
        if (parent < 0) continue;
        if (size_t(parent) >= i) { pose->clear(); return; }
        (*pose)[i] = xform_mul((*pose)[size_t(parent)], (*pose)[i]);
    }
}

void sample_meeting(const Matinee& m, const Matinee::DirectorSample& shot,
                    const MeetingClips& clips, const AliceMesh& body, const AliceMesh& cat,
                    MeetingFrame* frame) {
    frame->alice.clear();
    frame->cat.clear();
    if (!shot.data || !std::isfinite(shot.position)) return;
    auto* package = shot.data;
    while (package->outer) package = package->outer;
    Name name;
    if (!apt::existing_name("Chapter1_W1_Cin_121b", &name) || !(package->name == name)) return;
    Part heroine, companion;
    heroine.visible = true;
    const auto groups = apt::property(shot.data, "InterpGroups");
    for (int i = 0; i < groups.array().num; ++i) {
        auto* group = groups.element(i).object();
        const auto id = apt::property(group, "GroupName").as<Name>(PropKind::Name);
        if (apt::existing_name("Alice", &name) && id == name)
            sample_part(m, group, shot.position, clips.meet, clips.walk, heroine);
        if (apt::existing_name("Cat", &name) && id == name)
            sample_part(m, group, shot.position, clips.talk, clips.idle, companion);
    }
    // The movie actor's component is 79 units below the absolute move track.
    // The player capsule has a different half-height and stays in the simulation.
    if (valid_clip(clips.meet, body.bones.size()) && valid_clip(clips.walk, body.bones.size()))
        sample_pose(m, heroine, shot.position, 79.f, body, &frame->alice_world,
                    &frame->alice, &frame->blend);
    sample_pose(m, companion, shot.position, 0.f, cat, &frame->cat_world, &frame->cat, &frame->blend);
}

} // namespace amr::vita
