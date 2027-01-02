// Optional visual layer for the W1 meeting. No simulation object survives a sample.
#pragma once

#include "core/matinee.h"
#include "vita/alice_file.h"

namespace amr::vita {

struct MeetingClips {
    AliceAnim meet, walk, talk, idle;
    bool load(const std::string& path, AliceMesh* cat, AliceMesh* head, std::string* error);
};

struct MeetingFrame {
    Mat4 alice_world{}, cat_world{};
    std::vector<BoneXform> alice, cat; // component space, empty when absent
    std::vector<BoneXform> blend;       // local space scratch
};

// Interpolate in local space, then compose once for body and accessories.
// No clip wraps at its final key, even when a cut is held.
void meeting_pose(const AliceMesh& mesh, const AliceAnim& first, float time,
                  const AliceAnim* overlay, float overlay_time, float weight,
                  std::vector<BoneXform>* pose, std::vector<BoneXform>* scratch);

void sample_meeting(const Matinee& matinee, const Matinee::DirectorSample& shot,
                    const MeetingClips& clips, const AliceMesh& body, const AliceMesh& cat,
                    MeetingFrame* frame);

} // namespace amr::vita
