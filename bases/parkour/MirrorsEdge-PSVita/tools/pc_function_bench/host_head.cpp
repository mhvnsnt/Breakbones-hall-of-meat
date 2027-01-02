// The head of a policeman: what he looks at. The two bones that the function measures are answered from the row.
#include "core/animtree.h"
#include "core/natives_engine.h"
#include "core/pose_plan.h"
#include "core/world.h"
#include "host.h"

#include <stdexcept>

using pcbench::Bench;

namespace {
int draws = 0;
uint32_t given_rand() { return pcbench::current->loose("draw" + std::to_string(draws++)); }

struct GivenTree {
    struct BoneMatrices {
        void prepare(const std::vector<int>&) const {}
        bool get(int bone, amr::Mat4& out) const {
            auto& b = *pcbench::current;
            const char* key = bone == 0 ? "breast" : "sight";
            const int at = bone == 0 ? 8 : 12;
            for (int k = 0; k < 3; ++k) out.m[at + k] = b.number(std::string(key) + "+" + std::to_string(4 * k));
            return true;
        }
    };
    amr::HeadAim aim;
    int head_chest() const { return 0; }
    bool find_bone_index(amr::Name name, int* out) const {
        *out = amr::names().str(name) == "EyeJoint" ? 1 : 2;
        return true;
    }
    bool bone_matrices(BoneMatrices&, bool) const { return true; }
    const amr::HeadAim& head_aim() const { return aim; }
    void aim_head(const amr::HeadAim& next) { aim = next; }
    const amr::SkelMesh* mesh() const { return nullptr; }
} tree;
GivenTree* given_tree(amr::World&, amr::Object*) { return &tree; }
}  // namespace

#define animtree_runtime given_tree
#define AnimTreeRuntime GivenTree
#define core_natives_noise_rand given_rand
#include "core/me_training.cpp"
#undef core_natives_noise_rand
#undef AnimTreeRuntime
#undef animtree_runtime

using namespace amr;

namespace {
const pcbench::Register focus("head_focus", [](Bench& b) {
    return [&b] {
        tree.aim = {};
        head_focus(b.world, b.object("self"));
    };
});
const pcbench::Register lids("eyelids_blink", [](Bench& b) {
    return [&b] {
        draws = 0;
        blink(b.world, b.object("self"));
        b.loose("draws") = draws;
    };
});
}  // namespace
