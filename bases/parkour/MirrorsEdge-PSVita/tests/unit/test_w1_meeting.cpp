#include "test.h"
#include "vita/w1_meeting.h"

using namespace amr;
using namespace amr::vita;

namespace {
AliceMesh pair_mesh() {
    AliceMesh mesh;
    mesh.bones.resize(2);
    mesh.bones[1].parent = 0;
    mesh.bones[1].ref.pos.z = 3.f;
    mesh.root_bone = 0;
    return mesh;
}
AliceAnim motion(float y) {
    AliceAnim clip;
    clip.duration = 1.f;
    clip.tracks.resize(1);
    clip.tracks[0].pos = {{0.f, 0.f, 0.f}, {0.f, y, 0.f}};
    return clip;
}
}

TEST(w1_meeting_holds_last_sample_and_keeps_mesh_offset) {
    auto mesh = pair_mesh();
    const auto clip = motion(44.f);
    std::vector<BoneXform> pose, scratch;
    meeting_pose(mesh, clip, 3.f, nullptr, 0.f, 0.f, &pose, &scratch);
    CHECK_EQ(pose.size(), 2u);
    CHECK_EQ(pose.at(0).pos.y, 44.f);
    CHECK_EQ(pose.at(1).pos.y, 44.f);
    CHECK_EQ(pose.at(1).pos.z, 3.f);
    meeting_pose(mesh, clip, 0.f, nullptr, 0.f, 0.f, &pose, &scratch);
    CHECK_EQ(pose.at(1).pos.y, 0.f);
}

TEST(w1_meeting_blends_local_layers_before_parent_composition) {
    auto mesh = pair_mesh();
    const auto talk = motion(4.f);
    const auto walk = motion(12.f);
    std::vector<BoneXform> pose, scratch;
    meeting_pose(mesh, talk, 1.f, &walk, 1.f, .25f, &pose, &scratch);
    CHECK_EQ(pose.at(0).pos.y, 6.f);
    CHECK_EQ(pose.at(1).pos.y, 6.f);
    meeting_pose(mesh, talk, 1.f, &walk, 0.f, 1.f, &pose, &scratch);
    CHECK_EQ(pose.at(1).pos.y, 0.f);
    mesh.bones[0].parent = 1;
    meeting_pose(mesh, talk, 0.f, nullptr, 0.f, 0.f, &pose, &scratch);
    CHECK(pose.empty());
}
