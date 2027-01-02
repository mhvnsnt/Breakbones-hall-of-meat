// The pedestrians in the picture: everybody of one mesh in one draw. The PC gives each his own draw and his own
// material; here all have one picture, and the square of it that his clothes take is written into his vertices.
#pragma once

#include <array>
#include <atomic>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/crowd.h"
#include "core/drawn_poses.h"
#include "vita/me_mesh_level.h"
#include "vita/skin_kernel.h"

namespace amr::vita {

class MeCrowdDraw {
public:
    // Room of one picture: this many bodies at their full detail, and more when some are far.
    static constexpr size_t kBodies = 32, kPeople = 64;
    // The indices of a mesh are written this many times in a row. More people take another draw.
    static constexpr size_t kCopies = 16;
    // M_PedsMaterial multiplies the picture by this.
    static constexpr float kTint = .35f;

    // People of one mesh and one level, side by side in the vertices.
    struct Group {
        size_t mesh = 0, first_vertex = 0, people = 0;
    };

    // False without crowd.list, or with a broken file, with the reason.
    bool load(const std::string& dir, std::string& error);
    // The bodies, each followed by its lighter levels.
    const std::vector<AliceMesh>& meshes() const { return meshes_; }
    size_t vertex_capacity() const { return capacity_; }

    // On the game thread. `bodies` evaluates the poses later, before skin().
    void capture(World& w, const Frustum& frustum, const LevelView& view, DrawnPoses& bodies);
    void hide() { people_ = 0, groups_.clear(); }
    // Between the poses and the picture: where the vertices go, then any number of threads in run_lane().
    void begin_skin(AliceDrawVertex* out);
    void run_lane();
    const std::vector<Group>& groups() const { return groups_; }

    size_t people() const { return people_; }
    size_t vertices() const { return vertices_; }
    size_t left_out() const { return left_out_; }  // in view and without room
    size_t bytes() const;
    const std::vector<std::string>& undrawn() const { return undrawn_; }

private:
    struct Body {
        std::string path;
        size_t first = 0;  // in meshes_, its lighter levels behind it
        std::vector<AliceLevelRule> rules;
        NpcSphere bind;
    };
    struct Clothes {
        std::array<float, 2> corner{};
        std::map<size_t, std::vector<std::array<uint16_t, 2>>> uv;  // by mesh, made with crowd.list
    };
    struct Person {
        std::vector<BoneXform> pose;
        Mat4 placement;
        const std::array<uint16_t, 2>* uv = nullptr;
        size_t mesh = 0, first_vertex = 0;
        float distance_sq = 0;
    };
    struct Lane {
        SkinPalette bones;
        std::vector<AliceDrawVertex> vertices;
    };
    std::vector<AliceMesh> meshes_;
    std::vector<Body> bodies_;
    std::map<std::string, Clothes> clothes_;
    // What an object of the game is here. Read again when packages come or go.
    uint64_t revision_ = ~uint64_t(0);
    struct Known {
        int body = -1;
        const SkelMesh* same = nullptr;  // the skeleton of the game that was compared, and is his
    };
    std::map<const Object*, Known> known_bodies_;
    std::map<const Object*, Clothes*> known_clothes_;
    std::map<const Object*, int> drawn_level_;  // of a component, for the hysteresis
    std::vector<CrowdPerson> all_;
    std::vector<Person> rows_;
    std::vector<size_t> order_;
    std::vector<BoneXform> root_;
    std::vector<Group> groups_;
    std::vector<std::string> undrawn_;
    size_t capacity_ = 0, people_ = 0, vertices_ = 0, left_out_ = 0;
    AliceDrawVertex* out_ = nullptr;
    std::atomic<size_t> next_{0}, lane_{0};
    std::array<Lane, 3> lanes_;

    Known& body_of(const Object* mesh);
    Clothes* clothes_of(const Object* material);
    const std::array<uint16_t, 2>* uv_of(Clothes& clothes, size_t mesh);
    void note(const Object* what, const char* why);
};

}  // namespace amr::vita
