#pragma once
#include "core/me_trace.h"
#include "core/particle_source.h"
#include "core/player.h"
#include "me_skin_rows.h"
#include "vita/me_sp01_vita.h"
#include <cstdio>

namespace amr::vita {
// Who could be in the picture and who is: one line per person and tick, for tools/route_people.py.
// Skins the bodies as the console does, because a body is drawn from the tick of its first skin.
class RoutePeople {
    std::FILE* out_ = nullptr;
    std::vector<AliceDrawVertex> arms_, legs_;
    SkinRows buffers_;
public:
    explicit RoutePeople(const char* path) {
        if (path && !(out_ = std::fopen(path, "w"))) throw std::runtime_error("cannot write the table of people");
        if (out_) std::fprintf(out_, "frame\tzone\tperson\thidden\thealth\tdistance\tview\tclear\trow\tdrawn\trendered\n");
    }
    RoutePeople(const RoutePeople&) = delete;
    ~RoutePeople() { if (out_) std::fclose(out_); }
    bool enabled() const { return out_; }
    void prepare(Sp01VitaCharacters& cast) {
        if (!out_) return;
        arms_.resize(cast.upper.vertices.size());
        legs_.resize(cast.parts.at(0).vertices.size());
    }
    void sample(Sp01VitaSession& game, int frame) {
        if (!out_) return;
        auto& w = game.story().scene.world;
        auto& cast = game.characters();
        buffers_.fit(cast);
        if (!cast.skin_multi(arms_.data(), legs_.data(), buffers_.outputs(), buffers_.size()))
            throw std::runtime_error("cannot skin the cast");
        PlayerCameraPOV pov;
        std::string why;
        if (!game.player_view(pov, why)) throw std::runtime_error(why);
        Camera eye;
        eye.znear = 0.f;
        eye.zfar = 1000000.f;
        constexpr float aspect = 960.f / 544.f;
        camera_set_view(eye, pov.location, pov.rotation, pov.fov, aspect);
        const auto frustum = frustum_from_camera(eye, aspect);
        auto* player = w.get_object(w.local_player()->controller(), "Pawn");
        auto* bots = w.linker().find_class("TdGame.TdBotPawn");
        for (auto* a : w.actors()) {
            if (!a || a == player || !bots || !a->is_a(bots) || !w.is_live(a)) continue;
            auto* body = apt::property(a, "Mesh3p").object();
            const bool hidden = w.get_bool(a, "bHidden") || !w.actor_render_visible(a) ||
                                (body && w.get_bool(body, "HiddenGame"));
            const Vec3 p = w.get_vec(a, "Location");
            const Vec3 d{p.x - pov.location.x, p.y - pov.location.y, p.z - pov.location.z};
            const float far = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
            // The middle of the body, or its envelope only.
            const int view = sphere_in_frustum(frustum, p, 0.f) ? 2 : sphere_in_frustum(frustum, p, 220.f) ? 1 : 0;
            SweepHit hit;
            const bool clear = view && !hidden && collision_world() &&
                               (!me_trace::world_ray(player, pov.location, p, 0xa2286, hit) || hit.actor == a);
            int row = -1;
            for (size_t i = 0; i < cast.live_npc_count(); ++i)
                if (cast.live_npc(i).actor == a) row = int(i);
            const bool drawn = row >= 0 && cast.draw_mesh(size_t(row)) >= 0 && cast.npc_skin_serial(size_t(row));
            std::fprintf(out_, "%d\t%d\t%s\t%d\t%d\t%.0f\t%d\t%d\t%d\t%d\t%.4f\n", frame, game.active_zone_index(),
                         names().str(a->name).c_str(), int(hidden), apt::property(a, "Health").as<int>(PropKind::Int),
                         double(far), view, int(clear), row, int(drawn), double(w.get_float(a, "LastRenderTime")));
        }
    }
};
} // namespace amr::vita
