// ME_LIGHT_TABLE=file: the light of everybody of the route, every ME_LIGHT_EVERY ticks (10), with the lamps in it.
// Mesh1p is the cached player light before the secondary texture. No fresh query, so no lamp or ray counts.
// ME_LIGHT_STAND="8000 9000": the last drawn policeman, put where she stands, to see the light of any place of the route.
// ME_LIGHT_MODEL=file: take him from there.
// ME_LIGHT_AT=file: rows of NAME WHO TICK X Y Z YAW EYE_X EYE_Y EYE_Z EYE_YAW EYE_PITCH FOV, angles in degrees. From TICK on,
// the first drawn body whose name holds WHO is put at that place, for a picture of the PC with a known camera.
// ME_LIGHT_PEOPLE=dir and ME_LIGHT_FRAMES="7000 7100": the drawn people of these ticks for me_path_view --people.
#pragma once

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#include "core/character_light.h"
#include "core/me_world.h"
#include "me_people_file.h"
#include "me_route_people.h"

namespace amr::vita {

class RouteLight {
    std::FILE* table_ = nullptr;
    std::string dir_;
    std::set<int> frames_, stand_;
    me::Person model_;
    Vec3 model_at_{};
    int every_ = 10;
    struct Place { std::string name, who; int tick = 0; Vec3 at{}; float yaw = 0; Vec3 eye{}; float eye_yaw = 0, pitch = 0, fov = 90; };
    std::vector<Place> places_;
    std::vector<AliceDrawVertex> arms_, legs_;
    std::vector<std::vector<AliceDrawVertex>> buffers_;
    std::vector<AliceDrawVertex*> outputs_;
    static constexpr float kDegree = 3.14159265f/180;

public:
    RouteLight() {
        if (const char* path = std::getenv("ME_LIGHT_TABLE"); path && !(table_ = std::fopen(path, "w")))
            throw std::runtime_error("cannot write the table of light");
        if (const char* n = std::getenv("ME_LIGHT_EVERY")) every_ = std::max(1, std::atoi(n));
        if (const char* dir = std::getenv("ME_LIGHT_PEOPLE")) dir_ = dir;
        if (const char* list = std::getenv("ME_LIGHT_FRAMES")) {
            std::istringstream in(list);
            for (int f; in >> f;) frames_.insert(f);
        }
        if (const char* list = std::getenv("ME_LIGHT_STAND")) {
            std::istringstream in(list);
            for (int f; in >> f;) stand_.insert(f);
        }
        if (const char* path = std::getenv("ME_LIGHT_MODEL")) {  // the first person of another people file
            std::vector<me::Person> all;
            me::PeopleFile(path, false).people(all);
            model_ = all.at(0);
            Vec3 lo{INFINITY, INFINITY, INFINITY}, hi{-INFINITY, -INFINITY, -INFINITY};
            for (const auto& v : model_.vertices) {
                lo = {std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z)};
                hi = {std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z)};
            }
            model_at_ = {(lo.x+hi.x)/2, (lo.y+hi.y)/2, lo.z + 90};
        }
        if (const char* path = std::getenv("ME_LIGHT_AT")) {
            std::ifstream in(path);
            for (Place p; in >> p.name >> p.who >> p.tick >> p.at.x >> p.at.y >> p.at.z >> p.yaw >> p.eye.x >> p.eye.y >> p.eye.z >>
                          p.eye_yaw >> p.pitch >> p.fov;) places_.push_back(p);
            if (places_.empty()) throw std::runtime_error("no places in ME_LIGHT_AT");
        }
        if (!dir_.empty()) std::filesystem::create_directories(dir_);
        if (table_) std::fprintf(table_, "frame\tzone\tperson\tx\ty\tz\tdistance\tview\tlamps\trays\tred\tgreen\tblue\t"
                                         "lamp_red\tlamp_green\tlamp_blue\tdx\tdy\tdz\tparts\n");
    }
    RouteLight(const RouteLight&) = delete;
    ~RouteLight() { if (table_) std::fclose(table_); }
    bool enabled() const { return table_ || !frames_.empty() || !places_.empty(); }

    void prepare(Sp01VitaCharacters& cast) {
        if (frames_.empty() && places_.empty()) return;
        arms_.resize(cast.upper.vertices.size());
        legs_.resize(cast.parts.at(0).vertices.size());
        for (auto size : cast.draw_capacities()) buffers_.emplace_back(size);
        for (auto& row : buffers_) outputs_.push_back(row.data());
    }

    // The light of `actor` with nothing remembered: a report must not change what the game shows.
    static LightSphere now(World& w, Object* actor, Object* mesh, std::vector<CharacterLights::Part>* parts = nullptr,
                           const Vec3* place = nullptr, LightSphere* cast = nullptr) {
        auto& lights = w.vm().me_state->character_lights;
        const auto set = CharacterLights::settings(w, mesh);
        const Vec3 at = place ? *place : w.get_vec(actor, "Location");
        auto light = lights.sum(w, actor, at, set, false, parts, cast);
        light.add(lights.sum(w, actor, at, set, true, parts, cast));
        return light;
    }

    static NpcSphere me_vertex_sphere(const std::vector<AliceDrawVertex>& vertices) {
        Vec3 lo{INFINITY, INFINITY, INFINITY}, hi{-INFINITY, -INFINITY, -INFINITY};
        for (const auto& v : vertices) {
            lo = {std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z)};
            hi = {std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z)};
        }
        const Vec3 c{(lo.x+hi.x)/2, (lo.y+hi.y)/2, (lo.z+hi.z)/2}, d{hi.x-c.x, hi.y-c.y, hi.z-c.z};
        return {c, std::sqrt(d.x*d.x + d.y*d.y + d.z*d.z)};
    }

    // One camera before him, on the first side that has a free view.
    void camera_before(World& w, Sp01VitaSession& game, Object* actor, int frame, std::vector<me::Person>& people, size_t who) {
        std::ofstream cameras(dir_ + "/cameras.tsv", std::ios::app);
        const Vec3 at = w.get_vec(actor, "Location");
        const float yaw = float(w.get_rot(actor, "Rotation").yaw)*3.14159265f/32768;
        for (const float side : {.6f, -.6f, 1.2f, -1.2f, 0.f, 2.f, -2.f, 3.14f}) {
            const Vec3 eye{at.x + 210*std::cos(yaw+side), at.y + 210*std::sin(yaw+side), at.z + 45};
            SweepHit hit;
            if (me_trace::world_ray(actor, {at.x, at.y, at.z + 40}, eye, 0x2286, hit)) continue;
            const std::string name = "f" + std::to_string(frame) + "_" + people[who].name;
            me::PeopleFile(dir_ + "/" + name + ".people", true).people(people);
            cameras << 'E' << game.active_zone_index() << '\t' << name << '\t' << eye.x << '\t' << eye.y << '\t' << eye.z
                    << '\t' << std::remainder(yaw+side+3.14159265f, 2*3.14159265f) << "\t-0.13\t70\t1\t2\t" << w.time() << '\n';
            return;
        }
    }

    void sample(Sp01VitaSession& game, int frame) {
        const bool row = table_ && frame % every_ == 0, stand = stand_.count(frame),
                   place = std::any_of(places_.begin(), places_.end(), [&](const Place& p) { return frame >= p.tick; }),
                   picture = frames_.count(frame) || place;
        if (!row && !picture && !stand) return;
        auto& w = game.story().scene.world;
        if (!w.vm().me_state || !w.local_player()) return;
        PlayerCameraPOV pov;
        std::string why;
        if (!game.player_view(pov, why)) return;
        if (row) {
            Camera eye;
            eye.znear = 0.f;
            eye.zfar = 1000000.f;
            camera_set_view(eye, pov.location, pov.rotation, pov.fov, 960.f / 544.f);
            const auto frustum = frustum_from_camera(eye, 960.f / 544.f);
            auto* player = w.get_object(w.local_player()->controller(), "Pawn");
            // The pawn row below asks again for Mesh3p. Its bounce differs from the one in her hands.
            const auto& first = game.characters().player_light();
            if (first.lit) {
                const auto& s = first.arms;
                std::fprintf(table_, "%d\t%d\tMesh1p\t%.9g\t%.9g\t%.9g\t\t\t\t\t%.9g\t%.9g\t%.9g\t"
                             "%.9g\t%.9g\t%.9g\t%.9g\t%.9g\t%.9g\t\n",
                             frame, game.active_zone_index(), double(first.at.x), double(first.at.y), double(first.at.z),
                             double(s.ambient[0]), double(s.ambient[1]), double(s.ambient[2]),
                             double(s.lamp[0]), double(s.lamp[1]), double(s.lamp[2]),
                             double(s.direction.x), double(s.direction.y), double(s.direction.z));
            }
            auto* pawns = w.linker().find_class("TdGame.TdPawn");
            for (auto* a : w.actors()) {
                if (!a || !pawns || !a->is_a(pawns) || !w.is_live(a)) continue;
                auto* body = apt::property(a, "Mesh3p").object();
                if (!body || (a != player && !w.actor_render_visible(a))) continue;
                std::vector<CharacterLights::Part> parts;
                const auto before = w.vm().me_state->character_lights.counts;
                const auto light = now(w, a, body, &parts);
                const auto& after = w.vm().me_state->character_lights.counts;
                const auto shade = character_shade(light);
                const Vec3 p = w.get_vec(a, "Location");
                const Vec3 d{p.x-pov.location.x, p.y-pov.location.y, p.z-pov.location.z};
                SweepHit hit;
                const bool seen = a != player && sphere_in_frustum(frustum, p, 0.f) && collision_world() &&
                                  (!me_trace::world_ray(player, pov.location, p, 0xa2286, hit) || hit.actor == a);
                std::fprintf(table_, "%d\t%d\t%s\t%.1f\t%.1f\t%.1f\t%.0f\t%d\t%d\t%d\t%.4f\t%.4f\t%.4f\t%.4f\t%.4f\t%.4f\t%.3f\t%.3f\t%.3f\t",
                             frame, game.active_zone_index(), names().str(a->name).c_str(), double(p.x), double(p.y), double(p.z),
                             double(std::sqrt(d.x*d.x + d.y*d.y + d.z*d.z)), int(seen), int(after.near-before.near),
                             int(after.rays-before.rays), double(shade.ambient[0]), double(shade.ambient[1]), double(shade.ambient[2]),
                             double(shade.lamp[0]), double(shade.lamp[1]), double(shade.lamp[2]),
                             double(shade.direction.x), double(shade.direction.y), double(shade.direction.z));
                for (const auto& part : parts)
                    std::fprintf(table_, "%s=%.3f,%.3f,%.3f ", part.light->actor->path().c_str(), double(part.color[0]),
                                 double(part.color[1]), double(part.color[2]));
                std::fprintf(table_, "\n");
            }
        }
        if (stand && !model_.vertices.empty()) {
            auto* pawn = w.get_object(w.local_player()->controller(), "Pawn");
            const Vec3 at = w.get_vec(pawn, "Location");
            std::vector<me::Person> people{model_};
            for (auto& v : people[0].vertices) v.x += at.x-model_at_.x, v.y += at.y-model_at_.y, v.z += at.z-model_at_.z;
            people[0].name = "stand";
            people[0].light = now(w, pawn, apt::property(pawn, "Mesh3p").object());
            camera_before(w, game, pawn, frame, people, 0);
        }
        if (!picture) return;
        auto& cast = game.characters();
        if (!cast.skin_multi(arms_.data(), legs_.data(), outputs_.data(), outputs_.size()))
            throw std::runtime_error("cannot skin the cast");
        std::vector<me::Person> people;
        std::vector<Object*> actors;
        std::vector<size_t> rows;
        std::vector<Object*> components;
        for (size_t i = 0; i < outputs_.size(); ++i) {
            // Placed skeletal actors have their own draw rows outside the live NPC array.
            const bool prop = i >= cast.kFirstProp;
            if (!prop && (i >= cast.live_npc_count() || !cast.npc_skin_serial(i))) continue;
            const int mesh = cast.draw_mesh(i);
            auto* component = const_cast<Object*>(cast.draw_component(i));
            auto* actor = prop ? (component ? component->outer : nullptr) : cast.live_npc(i).actor;
            if (mesh < 0 || !actor || !component) continue;
            const auto& m = cast.npcs.at(size_t(mesh));
            me::Person p;
            p.name = names().str(actor->name);
            p.light = now(w, actor, component);
            p.vertices.assign(buffers_[i].begin(), buffers_[i].begin() + std::ptrdiff_t(m.vertices.size()));
            p.indices = m.indices;
            for (const auto& s : m.sections) {
                const auto* material = s.material >= 0 && size_t(s.material) < m.materials.size() ? &m.materials[size_t(s.material)] : nullptr;
                p.sections.push_back({material && material->texture >= 0 ? m.textures.at(size_t(material->texture)) : "",
                                      material ? material->flags : 0, s.first_index, s.index_count, material ? material->second : 0});
            }
            if (const auto* shadow = cast.draw_shadow(i)) {
                p.shadow = *shadow;
                p.shadow_indices = shadow_triangles(m, 1000);
            }
            people.push_back(std::move(p));
            actors.push_back(actor);
            components.push_back(component);
            rows.push_back(i);
        }
        for (auto p = places_.begin(); p != places_.end();) {
            size_t i = 0;
            while (i < people.size() && people[i].name.find(p->who) == std::string::npos) ++i;
            if (frame < p->tick || i == people.size()) { ++p; continue; }
            const Vec3 was = w.get_vec(actors[i], "Location");
            const float turn = p->yaw*kDegree - float(w.get_rot(actors[i], "Rotation").yaw)*3.14159265f/32768;
            const float c = std::cos(turn), s = std::sin(turn);
            auto one = people[i];
            for (auto& v : one.vertices) {
                const float x = v.x-was.x, y = v.y-was.y, nx = v.nx/127.5f-1, ny = v.ny/127.5f-1;
                v.x = p->at.x + c*x - s*y, v.y = p->at.y + s*x + c*y, v.z += p->at.z-was.z;
                v.nx = uint8_t(std::clamp((c*nx - s*ny + 1)*127.5f + .5f, 0.f, 255.f));
                v.ny = uint8_t(std::clamp((s*nx + c*ny + 1)*127.5f + .5f, 0.f, 255.f));
            }
            std::vector<CharacterLights::Part> parts;
            LightSphere casts;
            one.light = now(w, actors[i], components[i], &parts, &p->at, &casts);
            one.shadow = {};
            if (const auto set = CharacterLights::settings(w, components[i]); set.casts) {
                NpcSphere body = me_vertex_sphere(one.vertices);
                const Vec3 e = p->eye, look{std::cos(p->eye_yaw*kDegree)*std::cos(p->pitch*kDegree), std::sin(p->eye_yaw*kDegree)*std::cos(p->pitch*kDegree), std::sin(p->pitch*kDegree)};
                const float depth = (body.center.x-e.x)*look.x + (body.center.y-e.y)*look.y + (body.center.z-e.z)*look.z;
                const Vec3 below{body.center.x, body.center.y, body.center.z - 3*body.radius};
                SweepHit hit;
                if (me_trace::world_or_mover_ray(w, actors[i], body.center, below, 0x2396, hit)) {
                    const float z = body.center.z - 3*body.radius*hit.time;
                    const float plane[4] = {hit.normal.x, hit.normal.y, hit.normal.z, hit.normal.x*below.x + hit.normal.y*below.y + hit.normal.z*z};
                    const auto shade = shadow_shade(casts);
                    one.shadow = body_shadow(shade, body, set.light_distance, set.shadow_distance, plane, 480/std::tan(p->fov*kDegree/2)*body.radius/depth);
                    one.shadow_indices = shadow_triangles(cast.npcs.at(size_t(cast.draw_mesh(rows[i]))), 1000);
                    std::fprintf(stderr, "shadow at %s: %d from %.2f %.2f %.2f left %.3f %.3f %.3f picture %.3f %.3f %.3f floor %.1f radius %.1f\n", p->name.c_str(),
                                 int(one.shadow.on), double(shade.towards.x), double(shade.towards.y), double(shade.towards.z), double(shade.left[0]), double(shade.left[1]),
                                 double(shade.left[2]), double(one.shadow.frame[0]), double(one.shadow.frame[1]), double(one.shadow.frame[2]), double(z), double(body.radius));
                }
            }
            std::vector<me::Person> alone{one};
            me::PeopleFile(dir_ + "/" + p->name + ".people", true).people(alone);
            std::ofstream(dir_ + "/cameras.tsv", std::ios::app) << 'E' << game.active_zone_index() << '\t' << p->name << '\t' << p->eye.x
                << '\t' << p->eye.y << '\t' << p->eye.z << '\t' << p->eye_yaw*kDegree << '\t' << p->pitch*kDegree << '\t' << p->fov << "\t1\t2\t" << w.time() << '\n';
            const auto shade = character_shade(one.light);
            std::fprintf(stderr, "light at %s tick %d %s: ambient %.3f %.3f %.3f lamp %.3f %.3f %.3f from %.2f %.2f %.2f\n", p->name.c_str(),
                         frame, one.name.c_str(), double(shade.ambient[0]), double(shade.ambient[1]), double(shade.ambient[2]),
                         double(shade.lamp[0]), double(shade.lamp[1]), double(shade.lamp[2]), double(shade.direction.x),
                         double(shade.direction.y), double(shade.direction.z));
            for (const auto& part : parts)
                std::fprintf(stderr, "    %s %.3f %.3f %.3f\n", part.light->actor->path().c_str(), double(part.color[0]),
                             double(part.color[1]), double(part.color[2]));
            p = places_.erase(p);
        }
        if (!frames_.count(frame)) return;
        for (size_t i = Sp01VitaCharacters::kFirstProp; i < outputs_.size(); ++i) {
            const int mesh = cast.draw_mesh(i);
            if (mesh < 0) continue;
            const auto& m = cast.npcs.at(size_t(mesh));
            auto* component = const_cast<Object*>(cast.prop_component(i));
            if (m.tangents.empty() || !component || !component->outer) continue;
            auto* actor = component->outer;
            me::Person p;
            p.name = actor->path();
            p.light = now(w,actor,component);
            p.vertices.assign(buffers_[i].begin(),buffers_[i].begin()+std::ptrdiff_t(m.vertices.size()));
            p.indices = m.indices;
            p.capture_paint(m,cast.draw_red(i));
            for (const auto& s : m.sections) {
                const auto& material = m.materials.at(s.material);
                p.sections.push_back({m.textures.at(material.texture),material.flags,s.first_index,s.index_count,material.second});
            }
            people.push_back(std::move(p));
            actors.push_back(actor);
        }
        for (size_t i = 0; i < people.size(); ++i) {
            camera_before(w, game, actors[i], frame, people, i);
            if (people[i].name.find("TdBotPawn") != std::string::npos) model_ = people[i], model_at_ = w.get_vec(actors[i], "Location");
        }
        std::fprintf(stderr, "light picture frame=%d people=%zu\n", frame, people.size());
    }
};
} // namespace amr::vita
