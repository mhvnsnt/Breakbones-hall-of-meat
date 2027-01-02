#pragma once
#include "automation/report.h"
#include "core/me_trace.h"
#include "core/particle_source.h"
#include "core/player.h"
#include "me_skin_rows.h"
#include "vita/me_sp01_vita.h"
#include <cstring>
#include <fstream>

namespace amr::vita {
// Every palette a run hands to the skin kernel, for tools/skin_kernel_proof.
// The old layout keeps the matrices as the actors gave them, so it records.
//   "ASP1", u32 meshes, { u32 length, name }, then { u32 mesh, u32 bones, Mat4[] }
struct Sp01SkinPoses {
    std::ofstream out;
    std::array<uint64_t, Sp01VitaCharacters::kMaxDraws> serials{};
    std::vector<Mat4> player;
    void number(uint32_t v) { out.write(reinterpret_cast<const char*>(&v), sizeof v); }
    void open(const char* path, const Sp01VitaCharacters& cast) {
        if (cast.skin_layout() != SkinLayout::Split) throw std::runtime_error("ME_ROUTE_POSES needs ME_SPLIT_SKIN");
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out.open(path, std::ios::binary);
        std::vector<std::string> names{"faith-upper.vsk", "faith-lower.vsk"};
        for (const auto& rig : cast.npc_rigs_) names.push_back(rig.mesh_file);
        for (const auto& weapon : cast.weapon_exports_) names.push_back(weapon.file());
        out.write("ASP1", 4);
        number(uint32_t(names.size()));
        for (const auto& name : names) {
            number(uint32_t(name.size()));
            out.write(name.data(), std::streamsize(name.size()));
        }
    }
    void write(uint32_t mesh, const std::vector<Mat4>& palette) {
        number(mesh);
        number(uint32_t(palette.size()));
        out.write(reinterpret_cast<const char*>(palette.data()), std::streamsize(palette.size() * sizeof(Mat4)));
    }
    void sample(const Sp01VitaCharacters& cast) {
        if (!out.is_open()) return;
        const auto& palette = cast.palette_;
        if (player.size() != palette.size() || std::memcmp(player.data(), palette.data(), palette.size() * sizeof(Mat4))) {
            player = palette;
            write(0, palette);
            write(1, palette);
        }
        const auto row = [&](size_t slot, int mesh, uint64_t serial, const std::vector<Mat4>& matrices) {
            if (mesh < 0 || !serial || serials[slot] == serial) return;
            serials[slot] = serial;
            write(uint32_t(mesh) + 2, matrices);
        };
        for (size_t i = 0; i < cast.live_npcs_.size(); ++i)
            if (cast.live_npcs_[i].visible)
                row(i, cast.live_npcs_[i].mesh, cast.npc_runtime_[i].skinned_serial, cast.npc_runtime_[i].palette);
        for (size_t i = 0; i < cast.weapons_.size(); ++i)
            if (cast.weapons_[i].pose)
                row(cast.kPlayerWeapon + i, cast.weapons_[i].mesh, cast.weapons_[i].serial, cast.weapons_[i].pose->palette);
        for (size_t i = 0; i < cast.prop_draws_.size(); ++i)
            row(cast.kFirstProp + i, cast.prop_draws_[i].mesh, cast.prop_draws_[i].serial, cast.prop_draws_[i].palette);
    }
};

// The level of every body and weapon drawn, with what the choice was made from.
struct Sp01LevelTrace {
    std::ofstream out;
    void open(const std::string& path) {
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out.open(path);
        out << "frame\tslot\tmesh\tlevel\tdrawn_mesh\tvertices\tradius\tdepth\tsize\tphysics\tserial\n";
    }
    void sample(const Sp01VitaCharacters& cast, int frame) {
        const auto row = [&](size_t slot, int mesh, const Sp01VitaCharacters::Level& level, uint64_t serial) {
            if (cast.levels_[size_t(mesh)].first < 0 || !serial) return;
            const auto& view = cast.level_view_;
            const Vec3 at = level.bounds.center;
            const float depth = (at.x-view.eye.x)*view.forward.x + (at.y-view.eye.y)*view.forward.y + (at.z-view.eye.z)*view.forward.z;
            const int drawn = cast.draw_mesh(slot);
            out << frame << '\t' << slot << '\t' << mesh << '\t' << level.drawn << '\t' << drawn << '\t'
                << (drawn >= 0 ? cast.npcs[size_t(drawn)].vertices.size() : 0) << '\t' << level.bounds.radius << '\t' << depth << '\t'
                << me_level_size(level.bounds, view) << '\t' << (level.physics.asset() ? level.physics.asset()->path() : "-") << '\t' << serial << '\n';
        };
        for (size_t i = 0; i < cast.live_npcs_.size(); ++i)
            if (cast.live_npcs_[i].visible)
                row(i, cast.live_npcs_[i].mesh, cast.npc_runtime_[i].body, cast.npc_runtime_[i].skinned_serial);
        size_t gun = cast.kPlayerWeapon + 1;
        for (size_t i = 0; i < cast.live_npcs_.size(); ++i) {
            const auto& body = cast.live_npcs_[i];
            const auto& runtime = cast.npc_runtime_[i];
            if (!body.visible || gun >= cast.kFirstProp) continue;
            const auto& draw = cast.weapons_[gun - cast.kPlayerWeapon];
            if (!draw.pose || draw.pose != &runtime.weapon) continue;
            row(gun, cast.base_mesh(draw.mesh), runtime.gun, draw.serial);
            ++gun;
        }
    }
};

// Drive the same pose capture, row selection and skinning as scene_app.
// Evaluate bHidden on the actor independently of the cast filters. A missing
// rig or a full slot array must still fail the audit for a visible actor.
class RouteDraws {
    std::ofstream out;
    std::vector<AliceDrawVertex> arms, legs;
    SkinRows buffers;
    route::DrawAudit audit;
    std::ofstream skin;
    Sp01SkinPoses poses;
    Sp01LevelTrace levels;
    // One line per drawn row: two builds or layouts agree when the files do.
    void digest(int frame, int slot, int mesh, const std::vector<AliceDrawVertex>& row, size_t count) {
        uint64_t hash = 1469598103934665603ull, word;
        for (const auto *p = reinterpret_cast<const char*>(row.data()), *end = p + count * sizeof(AliceDrawVertex);
             p != end; p += sizeof word) {
            std::memcpy(&word, p, sizeof word);
            hash = (hash ^ word) * 1099511628211ull;
            hash ^= hash >> 29;
        }
        skin << frame << '\t' << slot << '\t' << mesh << '\t' << count << '\t' << hash << '\n';
    }
public:
    explicit RouteDraws(const std::string& table) {
        if (!std::getenv("ME_ROUTE_DRAWS")) return;
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out.open(table+".draws.tsv");
        skin.exceptions(std::ios::failbit | std::ios::badbit);
        skin.open(table+".skin.tsv");
        levels.open(table+".levels.tsv");
        skin << "frame\tslot\tmesh\tvertices\thash\n";
        out << "frame\tzone\tpawn\tx\ty\tz\tslot\tmesh\tserial\tlevel_visible\thidden\tskeletal_mesh\tresult\n";
    }
    bool enabled() const { return out.is_open(); }
    void prepare(Sp01VitaCharacters& cast) {
        if (!enabled()) return;
        arms.resize(cast.upper.vertices.size());
        legs.resize(cast.parts.at(0).vertices.size());
        if (const char* path = std::getenv("ME_ROUTE_POSES")) poses.open(path, cast);
    }
    void sample(Sp01VitaSession& game, int frame) {
        if (!enabled()) return;
        auto& w = game.story().scene.world;
        auto& cast = game.characters();
        buffers.fit(cast);
        if (!cast.skin_multi(arms.data(),legs.data(),buffers.outputs(),buffers.size()))
            throw std::runtime_error("draw audit failed to skin cast");
        poses.sample(cast);
        levels.sample(cast,frame);
        digest(frame,-2,0,arms,arms.size());
        digest(frame,-1,0,legs,legs.size());
        for (size_t i = 0; i < buffers.size(); ++i)
            if (const int mesh = cast.draw_mesh(i); mesh >= 0)
                digest(frame,int(i),mesh,buffers[i],cast.npcs[size_t(mesh)].vertices.size());
        PlayerCameraPOV pov;
        std::string why;
        if (!game.player_view(pov,why)) throw std::runtime_error(why);
        Camera eye;
        eye.znear = game.near_clip();
        constexpr float aspect = 960.f / 544.f;
        camera_set_view(eye,pov.location,pov.rotation,pov.fov,aspect);
        const auto frustum = frustum_from_camera(eye,aspect);
        auto* player = w.get_object(w.local_player()->controller(),"Pawn");
        auto* pawn = w.linker().find_class("Engine.Pawn");
        if (!pawn || !collision_world()) throw std::runtime_error("draw audit needs pawn class and collision");
        for (auto* a : w.actors()) {
            if (a == player || !a || !a->is_a(pawn) || !w.is_live(a) ||
                apt::property(a,"Health").as<int>(PropKind::Int) <= 0) continue;
            const auto p = w.get_vec(a,"Location");
            if (!sphere_in_frustum(frustum,p,0.f)) continue;
            SweepHit hit;
            if (me_trace::world_ray(player,pov.location,p,0xa2286,hit) && hit.actor != a) continue;
            int slot = -1, mesh = -1;
            uint64_t serial = 0;
            for (size_t i = 0; i < cast.live_npc_count(); ++i) {
                if (cast.live_npc(i).actor != a) continue;
                slot = int(i);
                mesh = cast.draw_mesh(i);
                serial = cast.npc_skin_serial(i);
                break;
            }
            const bool drawn = mesh >= 0 && size_t(mesh) < cast.npcs.size() && serial &&
                               !cast.npcs[mesh].vertices.empty();
            const Object* asset = nullptr;
            for (const char* key : {"Mesh3p","Mesh","SkeletalMeshComponent","HelicopterSkeletalMesh"}) {
                auto* component = apt::property(a,key).object();
                if (component && component->outer == a &&
                    (asset = apt::property(component,"SkeletalMesh").object())) break;
            }
            const bool hidden = w.get_bool(a,"bHidden");
            const char* result = audit.observe(hidden,drawn);
            out << frame << '\t' << game.active_zone_index() << '\t' << names().str(a->name)
                << '\t' << p.x << '\t' << p.y << '\t' << p.z << '\t' << slot << '\t' << mesh
                << '\t' << serial << '\t' << w.actor_render_visible(a) << '\t' << hidden
                << '\t' << (asset ? asset->path() : "-") << '\t' << result << '\n';
        }
    }
    int missing_count() const { return enabled() ? audit.missing : -1; }
    void finish() {
        if (!enabled()) return;
        out.flush();
        std::fprintf(stderr,"draw audit pawn-frames=%d missing=%d hidden=%d\n",
                     audit.checked,audit.missing,audit.hidden);
    }
};
} // namespace amr::vita
