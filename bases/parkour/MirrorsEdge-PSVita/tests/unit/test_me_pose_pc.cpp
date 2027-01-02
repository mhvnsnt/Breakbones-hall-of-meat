// The body of an armed Faith, seen from outside, against bones recorded in the PC game (tools/pc_oracle/record_pose.py).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>

#include "core/me_runtime.h"
#include "core/particle_source.h"
#include "core/pose_plan.h"
#include "test.h"

using namespace amr;

namespace {
struct PcPose {
    std::map<std::string, float> clips;  // the ones at full weight, with their time
    size_t mixed = 0;                    // how many are between 0 and 1
    std::vector<std::array<Vec3, 3>> axes;
};

std::map<int, PcPose> read_poses(const std::string& path, const std::string& mesh) {
    std::map<int, PcPose> out;
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        if (line.size() < 2 || (line[0] != 'B' && line[0] != 'S')) continue;
        std::istringstream row(line.substr(2));
        std::string tick, thing, name;
        row >> tick >> thing >> name;
        if (thing != mesh) continue;
        auto& pose = out[std::atoi(tick.c_str())];
        if (line[0] == 'S') {
            float weight = 0.f, time = 0.f;
            row >> weight >> time;
            if (weight >= .9999f) pose.clips[name] = time;
            else if (name != "TestAnim") ++pose.mixed;  // the face
        } else {
            std::array<Vec3, 3> axes;
            for (auto& a : axes) row >> a.x >> a.y >> a.z;
            pose.axes.push_back(axes);
        }
    }
    return out;
}

float angle(const Quat& ours, const std::array<Vec3, 3>& pc) {
    float sum = 0.f;
    const Vec3 unit[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (int i = 0; i < 3; ++i) {
        const auto a = quat_rotate(ours, unit[i]);
        sum += a.x * pc[size_t(i)].x + a.y * pc[size_t(i)].y + a.z * pc[size_t(i)].z;
    }
    return std::acos(std::clamp((sum - 1.f) * .5f, -1.f, 1.f)) * 57.29578f;
}

// The nine poses of one profile of an aim node, and where it points.
bool read_aim(Object* node, int profile, float x, float y, const SkelMesh& mesh, AimLayout& layout, AimPose& out) {
    const auto profiles = apt::property(node, "Profiles");
    if (profiles.array().num <= profile) return false;
    const auto entry = profiles.element(profile);
    const char* const ranges[2] = {"HorizontalRange", "VerticalRange"};
    out.at[0] = apt::property(node, "bInvertXAxis").as<bool>(PropKind::Bool) ? -x : x;
    out.at[1] = y;
    for (int i = 0; i < 2; ++i) {
        const float range = entry.field(ranges[i]).field(out.at[i] > 0.f ? "Y" : "X").as<float>(PropKind::Float);
        if (range != 0.f) out.at[i] /= std::fabs(range);
        out.at[i] = std::clamp(out.at[i], -1.f, 1.f);
    }
    auto bones = std::make_shared<std::vector<AimBone>>();
    for (size_t b = 0; b < mesh.bones.size(); ++b) bones->push_back({uint16_t(b), int16_t(b ? mesh.bones[b].parent : -1), nullptr});
    const auto parts = entry.field("AimComponents");
    for (int i = 0; i < parts.array().num; ++i) {
        const auto part = parts.element(i);
        static const char* const poses[3][3] = {{"LD", "LC", "LU"}, {"CD", "CC", "CU"}, {"RD", "RC", "RU"}};
        for (int column = 0; column < 3; ++column)
            for (int row = 0; row < 3; ++row) {
                const auto pose = part.field(poses[column][row]);
                layout.pose[column][row] = int(pose.data - part.data);
                layout.turn = int(pose.field("Quaternion").data - pose.data);
                layout.move = int(pose.field("Translation").data - pose.data);
            }
        const auto name = names().str(part.field("BoneName").as<Name>(PropKind::Name));
        for (auto& bone : *bones)
            if (mesh.bones[bone.bone].name == name) bone.poses = part.data;
    }
    out.bones = bones;
    return true;
}

struct Clip {
    AnimSequence seq;
    std::unique_ptr<SeqBinding> bind;
};

template <class T>
std::vector<T> plain_values(Object* node, const char* field) {
    const auto& array = apt::property(node, field).array();
    const auto* first = reinterpret_cast<const T*>(array.data);
    return array.num ? std::vector<T>(first, first + array.num) : std::vector<T>();
}
}  // namespace

// 00CF56F0 on the body that each tree was drawn with gives the list in the package. Another body needs its own.
TEST(me_pose_masks_are_made_on_the_body_that_wears_them) {
    const char* root = std::getenv("D");
    if (!root) {
        amrtest::skip("set D to the data root");
        return;
    }
    MeRuntime runtime;
    CHECK(runtime.boot(root, "INT", [](const std::string&) {}, MeRuntime::Use::OfflineCook));
    auto& lk = runtime.linker;
    std::map<std::string, SkelMesh> bodies;
    std::vector<Object*> masks;
    std::string error;
    for (size_t i = 0; i < lk.packages().size(); ++i)
        for (auto* object : lk.package_exports(i)) {
            if (!object || !object->cls || (object->flags & RF_ClassDefaultObject)) continue;
            const auto cls = names().str(object->cls->name), name = names().str(object->name);
            if (cls == "AnimNodeBlendPerBone") masks.push_back(object);
            if (cls == "SkeletalMesh" && (name == "SK_UpperBody" || name == "SK_TKY_Crim_Fixer" || name == "SK_TKY_Cop_Patrol" || name == "SK_Celeste"))
                CHECK(load_skeletal_bind_pose(lk, object, &bodies[name], &error));
        }
    int same = 0, celeste = 0;
    for (auto* node : masks) {
        const auto path = node->path();
        const char* own = path.find("AT_C1P") != std::string::npos ? "SK_UpperBody" : path.find("AT_C3P") != std::string::npos ? "SK_TKY_Crim_Fixer"
                        : path.find("AT_Cop") != std::string::npos ? "SK_TKY_Cop_Patrol" : nullptr;
        if (!own || !bodies.count(own)) continue;
        const auto on = [&](const SkelMesh& mesh, BoneMask& mask) {
            std::vector<int> first;
            for (const Name start : plain_values<Name>(node, "BranchStartBoneName"))
                for (size_t b = 0; b < mesh.bones.size(); ++b)
                    if (mesh.bones[b].name == names().str(start)) first.push_back(int(b));
            const auto* below = node->cls->find_prop(names().make("bOnlyJointsBelowParent"));
            return mask.set_branches(first, bool_get(below, node->props + below->offset), mesh);
        };
        BoneMask mask;
        const auto edge = on(bodies[own], mask);
        CHECK(mask.weight == plain_values<float>(node, "Child2PerBoneWeight"));
        CHECK(edge == plain_values<uint8_t>(node, "LocalToCompReqBones"));
        ++same;
        if (path.find("AT_C3P") == std::string::npos || !bodies.count("SK_Celeste")) continue;
        const auto stored = mask.weight;
        on(bodies["SK_Celeste"], mask);
        CHECK_EQ(mask.weight.size(), 102u);
        celeste += !std::equal(mask.weight.begin(), mask.weight.end(), stored.begin());
    }
    std::printf("    %d masks as in the package, %d of AT_C3P differ on Celeste\n", same, celeste);
    CHECK(same > 0);
}

// The rifle in both hands, on the spot and in a turn of the legs. The clips, their times and the aim come from the
// table. The masks, the aim poses and the clips come from the game data. The controls on the head and on the left
// arm (it holds the rifle) come after these nodes and are not made here, so these bones are left out.
TEST(me_pose_chest_of_armed_faith_follows_the_pc) {
    const char *root = std::getenv("D"), *table = std::getenv("ME_POSE_PC"), *aim_table = std::getenv("ME_POSE_AIM");
    if (!root || !table || !aim_table) {
        amrtest::skip("set D to the data root, ME_POSE_PC to a pose table of the rifle tape and ME_POSE_AIM to its aims");
        return;
    }
    MeRuntime runtime;
    CHECK(runtime.boot(root, "INT", [](const std::string&) {}, MeRuntime::Use::OfflineCook));
    auto& lk = runtime.linker;
    std::string error;
    SkelMesh mesh;
    Object *set_object = nullptr, *split_node = nullptr, *root_node = nullptr, *aim_node = nullptr;
    for (size_t i = 0; i < lk.packages().size(); ++i)
        for (auto* object : lk.package_exports(i)) {
            if (!object || !object->cls) continue;
            const auto cls = names().str(object->cls->name);
            if (cls == "SkeletalMesh" && names().str(object->name) == "SK_TKY_Crim_Fixer")
                CHECK(load_skeletal_mesh(lk, object, &mesh, &error));
            if (cls == "TdAnimSet" && names().str(object->name) == "AS_F3P_TwoHanded_Common") set_object = object;
            if (cls != "AnimNodeBlendPerBone" && cls != "TdAnimNodeDirBone") continue;
            if (object->path().find("AT_C3P") == std::string::npos) continue;
            const auto name = names().str(apt::property(object, "NodeName").as<Name>(PropKind::Name));
            if (name == "UpperBody_Split") split_node = object;
            if (name == "IgnoreRootTransformation") root_node = object;
            if (name == "StandArmed") aim_node = object;
        }
    CHECK_EQ(mesh.bones.size(), 108u);
    CHECK(set_object && split_node && root_node && aim_node);
    if (mesh.bones.size() != 108 || !set_object || !split_node || !root_node || !aim_node) return;
    AnimSet set;
    CHECK(load_anim_set(lk, set_object, &set, &error));
    std::map<std::string, Clip> clips;
    for (const auto& seq : set.sequences) {
        if (seq.name != "Stand" && seq.name != "standready" && seq.name != "StandTurn90Left") continue;
        auto& clip = clips[seq.name];
        clip.seq = seq;
        clip.bind = std::make_unique<SeqBinding>(clip.seq);
        clip.bind->bone_track_offsets.push_back(0);
        for (const auto& bone : mesh.bones) {
            for (size_t t = 0; t < set.bone_names.size(); ++t)
                if (set.bone_names[t] == bone.name) clip.bind->bone_tracks.push_back(int(t));
            clip.bind->bone_track_offsets.push_back(int(clip.bind->bone_tracks.size()));
        }
    }
    CHECK_EQ(clips.size(), 3u);
    if (clips.size() != 3) return;
    std::map<int, std::array<float, 3>> aims;
    {
        std::ifstream in(aim_table);
        std::string node;
        int tick;
        float x, y, profile;
        while (in >> tick >> node >> x >> y >> profile) aims[tick] = {x, y, profile};
    }
    const auto poses = read_poses(table, "2");
    PoseWork work;
    std::vector<BoneXform> local(mesh.bones.size()), out;
    const std::vector<size_t> bones{0, 1, 2, 3, 4, 45, 71, 72, 73, 98, 99, 100, 103, 104};
    for (const bool body : {true, false}) {
        BoneMask split, no_root;
        for (auto [mask, node] : {std::pair{&split, split_node}, std::pair{&no_root, root_node}}) {
            mask->weight = plain_values<float>(node, "Child2PerBoneWeight");
            CHECK_EQ(mask->weight.size(), mesh.bones.size());
            for (size_t b = 0; b < mask->weight.size(); ++b) (mask->weight[b] ? mask->all : mask->none).set(b);
            if (body) CHECK(mask->set_body(plain_values<uint8_t>(node, "LocalToCompReqBones"), mesh));
        }
        std::map<size_t, float> worst, worst_turn;
        int still = 0, turning = 0;
        for (const auto& [tick, pc] : poses) {
            const bool turn = pc.clips.count("StandTurn90Left");
            if (pc.mixed || pc.clips.size() != (turn ? 3u : 2u) || !pc.clips.count("Stand") || !pc.clips.count("standready") ||
                !aims.count(tick)) continue;
            ++(turn ? turning : still);
            PosePlan plan;
            plan.mesh = plan.reference = &mesh;
            plan.poses = 6;
            int16_t into = 1;
            for (const std::string name : {turn ? "StandTurn90Left" : "Stand", "standready"}) {
                ClipPose pose;
                pose.clip = clips[name].bind.get();
                pose.mesh = pose.reference = &mesh;
                pose.time = pc.clips.at(name);
                pose.length = pose.clip->seq.length;
                pose.looping = name[5] != 'T';
                plan.steps.push_back({PosePlan::Do::Clip, into++, 0, 0, int16_t(plan.clips.size()), -1, 1.f});
                plan.clips.push_back(pose);
            }
            plan.steps.push_back({PosePlan::Do::Mask, 3, 1, 2, 0, -1, 1.f, 1.f, &split});
            AimPose aim;
            const auto& at = aims[tick];
            CHECK(read_aim(aim_node, int(at[2]), at[0], at[1], mesh, plan.aim_layout, aim));
            plan.aims = {aim};
            plan.steps.push_back({PosePlan::Do::Aim, 4, 3, 0, 0, -1, 1.f});
            // Its first child is empty: the bind pose, in accumulator 5.
            plan.steps.push_back({PosePlan::Do::Mask, 0, 5, 4, 0, -1, 1.f, 1.f, &no_root});
            evaluate_pose(plan, BoneSet::first(mesh.bones.size()), work, local.data());
            compose_pose(mesh, local, out);
            for (const size_t b : bones) {
                auto& most = (turn ? worst_turn : worst)[b];
                most = std::max(most, angle(out[b].rot, pc.axes[b]));
            }
        }
        for (const bool turn : {false, true}) {
            std::printf("body %d, %s %d ticks, furthest from the PC in degrees:", body, turn ? "turn" : "still", turn ? turning : still);
            for (const auto& [b, most] : turn ? worst_turn : worst) std::printf(" %s %.2f", mesh.bones[b].name.c_str(), most);
            std::puts("");
        }
        CHECK(still > 40 && turning > 10);
        if (body) {
            for (const auto& [b, most] : worst) CHECK(most < .15f);
            // What moves the legs in a turn is not made here. The chest and the arms do not follow them.
            for (const auto& [b, most] : worst_turn) CHECK((b && b < 4) || b >= 98 || most < .15f);
        } else {
            // Mixed bone by bone, the hips turn with the root and the chest turns with the hips.
            CHECK(worst[1] > 10.f && worst[4] > 10.f && worst_turn[4] > 60.f);
        }
    }
}
