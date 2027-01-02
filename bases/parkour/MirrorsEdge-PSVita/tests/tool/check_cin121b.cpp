// Private-data check for amr_npc --cin121b. See docs/W1_MEETING.md.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "core/texture.h"
#include "vita/alice_file.h"

using namespace amr;
using namespace amr::vita;

namespace {

[[noreturn]] void fail(const std::string& message) {
    std::fprintf(stderr, "cin121b check failed: %s\n", message.c_str());
    std::exit(1);
}

void require(bool ok, const std::string& message) {
    if (!ok) fail(message);
}

float distance_sq(const Vec3& a, const Vec3& b) {
    const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
    return x * x + y * y + z * z;
}

// Find corresponding points on the neck seam by position and skin weights.
// The two meshes have separately quantised positions and inverse binds.
using Seam = std::vector<std::pair<size_t, size_t>>;
Seam neck_seam(const AliceMesh& cat, const AliceMesh& head) {
    require(cat.bones.size() == 63 && head.bones.size() == 63, "unexpected Cat skeleton");
    for (size_t i = 0; i < cat.bones.size(); ++i)
        require(cat.bones[i].name == head.bones[i].name &&
                    cat.bones[i].parent == head.bones[i].parent, "head pose order");
    Seam seam;
    for (size_t i = 0; i < cat.vertices.size(); ++i) {
        const auto& a = cat.vertices[i];
        for (size_t j = 0; j < head.vertices.size(); ++j) {
            const auto& b = head.vertices[j];
            if (distance_sq(a.pos, b.pos) < .25f * .25f &&
                !std::memcmp(a.bone, b.bone, sizeof a.bone) &&
                !std::memcmp(a.weight, b.weight, sizeof a.weight))
                seam.emplace_back(i, j);
        }
    }
    require(seam.size() >= 4, "no matching neck ring");
    return seam;
}

void check_map(const std::string& dir, const std::string& name) {
    TextureData map;
    std::string error;
    if (!read_vita_texture(dir + "/textures/" + name + ".vtex", &map, &error))
        fail(error);
    const int source_size = name == "cin121b_cat" ? 2048 : 512;
    require(map.name == name && map.srgb && map.format == TextureFormat::DXT1 &&
                map.width == source_size && map.height == source_size && !map.mips.empty(),
            name + " expected cooked diffuse map");
    std::vector<uint8_t> pixels;
    if (!decode_texture_mip(map.mips.front(), map.format, &pixels, &error)) fail(error);
    size_t opaque = 0;
    for (size_t i = 3; i < pixels.size(); i += 4) opaque += pixels[i] == 255;
    require(opaque > 0 && opaque * 4 == pixels.size(), name + " expected opaque diffuse");
}

void skin(const AliceMesh& mesh, const std::vector<BoneXform>& pose,
          std::vector<AliceDrawVertex>* vertices) {
    std::vector<Mat4> palette;
    alice_skin_palette(mesh, pose, Mat4{}, &palette);
    alice_skin_vertices(mesh, palette, vertices);
    for (const auto& v : *vertices)
        if (!(std::fabs(v.x) < 225 && std::fabs(v.y) < 225 && std::fabs(v.z) < 225))
            fail("non-finite or displaced vertex");
}

void check_clip(const std::string& path, const char* name, unsigned frames, const AliceMesh& body,
                const AliceMesh* head = nullptr, const Seam& seam = {}) {
    AliceAnim anim;
    std::string error;
    if (!load_alice_anim(path, &anim, &error)) fail(error);
    require(anim.name == name && anim.frames == frames && std::fabs(anim.rate - 30) < .01f &&
                std::fabs(anim.duration * 30 - frames) < .01f, path + " Matinee key");
    std::set<unsigned> tracks;
    for (const auto& t : anim.tracks) {
        require(t.bone < body.bones.size() && tracks.insert(t.bone).second, path + " bone map");
        const auto& bone = body.bones[t.bone];
        if (head && (bone.name == "Face_Eye_Right" || bone.name == "Face_Eye_Left")) {
            require(t.rot.size() > 1, path + " missing eye motion");
            const auto& r = bone.ref.rot;
            for (const auto& q : t.rot)
                require(std::fabs(q.x * r.x + q.y * r.y + q.z * r.z + q.w * r.w) > .95f,
                        path + " eye rotation outside the socket");
        }
        if (bone.name == "Bip01" && !head) {
            require(t.pos.size() > 1, path + " missing pelvis motion");
            for (const auto& p : t.pos)
                require(std::fabs(p.y) < 8, path + " doubles the actor's movement");
        }
    }
    require(tracks.size() == body.bones.size(), path + " missing pose channels");
    std::vector<BoneXform> pose;
    std::vector<AliceDrawVertex> body_vertices, head_vertices;
    float worst = 0;
    for (unsigned f = 0; f < frames; ++f) {
        alice_pose(body, anim, float(f) / 30, false, false, &pose);
        skin(body, pose, &body_vertices);
        if (!head) continue;
        skin(*head, pose, &head_vertices);
        for (const auto& pair : seam) {
            const auto& a = body_vertices[pair.first];
            const auto& b = head_vertices[pair.second];
            worst = std::max(worst, distance_sq({a.x, a.y, a.z}, {b.x, b.y, b.z}));
        }
    }
    require(worst < .3f * .3f, path + " detached neck seam");
    std::printf("%s: %u frames, %zu tracks", name, frames, tracks.size());
    if (head) std::printf(", %zu seam pairs, max gap %.4f", seam.size(), std::sqrt(worst));
    std::puts("");
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::fprintf(stderr, "usage: amr_cin121b_check CIN121B_DIR ALICE_DIR\n");
        return 2;
    }
    const std::string dir = argv[1];
    AliceMesh cat, head, alice;
    std::string error;
    if (!load_alice_mesh(dir + "/cat.vsk", &cat, &error) ||
        !load_alice_mesh(dir + "/head.vsk", &head, &error) ||
        !load_alice_mesh(std::string(argv[2]) + "/alice.vsk", &alice, &error))
        fail(error);
    const Seam seam = neck_seam(cat, head);
    require(alice.bones.size() == 104, "expected SK_AliceW");
    require(cat.textures == std::vector<std::string>{"cin121b_cat"} &&
                head.textures == std::vector<std::string>{"cin121b_cat", "cin121b_eyes"},
            "unexpected Cat material bindings");
    for (const auto& name : head.textures) check_map(dir, name);
    check_clip(dir + "/cat_talk.van", "CHCat_CH1_2_1K_Talk", 421, cat, &head, seam);
    check_clip(dir + "/cat_idle.van", "CHCat_Chap_Idle", 161, cat, &head, seam);
    check_clip(dir + "/alice_meet.van", "Alice_CH1_2_1b_CHCatMeeting", 791, alice);
    check_clip(dir + "/alice_walk.van", "Alice_CH1_Entry_Walk", 88, alice);
}
