#pragma once
// What the particles of a route cost, without a console: ME_PARTICLES=<folder of tools/me_cook_particles> and
// ME_PARTICLE_COST=<out.tsv>. One line for each tick: tick, zone, commands, effects held, effects out of sight, particles alive,
// particles refused, batches, sprites, screens covered, kilo-instructions of the step and of the sprites, bytes of
// the pictures in view, sprites left out because nobody can see them, screens that they would have covered, screens of the smoke that
// can be drawn at half size, what they cost then, its parts.
// <out.tsv>.looks: material, light added (1) or not (0), ticks in view, screens covered on average over these ticks, at the most, its tick.
// <out.tsv>.sizes: tick, screens covered by added light, then by the rest in eight classes of the size of the sprite: under 1/32 of
// the height of the picture, 1/16, 1/8, 3/16, 1/4, 1/2, 1, and larger.
// ME_PARTICLE_SHOTS=<cameras of tools/me_path_view> with ME_PARTICLE_SHOTS_OUT=<folder>: the effects are looked at from each of
// these cameras in turn, 150 ticks each, and <folder>/<name>.particles holds the last tick (tools/particle_picture.h).
// ME_PARTICLE_VIEWS_OF="p112 p024", names of ME_PARTICLES/looks.tsv, with the same folder: the view of the player each time that a picture with such a word in its
// name is drawn, at most 8 views a word and 20 ticks apart. <folder>/views.tsv lists their cameras for me_path_view.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>

#include "core/me_world.h"
#include "core/particle_half.h"
#include "core/particle_life.h"
#include "core/particle_look.h"
#include "vita/me_sp01_vita.h"
#include "particle_picture.h"
#ifdef __APPLE__
#include <libproc.h>
#include <unistd.h>
#endif

namespace amr::me {
class ParticleCost {
public:
    ParticleCost() {
        const char* name = std::getenv("ME_PARTICLE_COST");
        if (name && particles::looks().size()) out_ = std::fopen(name,"w"), looks_ = std::string(name)+".looks", sizes_out_ = std::fopen((std::string(name)+".sizes").c_str(),"w");
        if (const char* shots = std::getenv("ME_PARTICLE_SHOTS")) {
            std::ifstream in(shots);
            for (std::string line; std::getline(in,line);) {
                std::istringstream row(line);
                Shot s;
                if (line[0] != '#' && row >> s.zone >> s.name >> s.eye.x >> s.eye.y >> s.eye.z >> s.yaw >> s.pitch >> s.fov) shots_.push_back(s);
            }
        }
        if (const char* words = std::getenv("ME_PARTICLE_VIEWS_OF")) {
            std::istringstream row(words);
            for (std::string word; row >> word;) words_.push_back({word});
        }
    }
    ~ParticleCost() {
        if (!out_) return;
        std::fclose(out_);
        if (sizes_out_) std::fclose(sizes_out_);
        std::ofstream looks(looks_);
        for (const auto& [name,c] : covered_) looks << name << '\t' << c.add << '\t' << c.ticks << '\t' << c.sum/c.ticks << '\t' << c.most << '\t' << c.at << '\n';
    }
    ParticleCost(const ParticleCost&) = delete;
    ParticleCost& operator=(const ParticleCost&) = delete;

    void tick(vita::Sp01VitaSession& game, int frame) {
        auto* life = particles::looks().size() ? game.story().scene.world.particle_life() : nullptr;
        if (!life) return;
        life->take_visual_commands(commands_);
        if (!out_ && shots_.empty() && words_.empty()) return;
        PlayerCameraPOV pov;
        std::string none;
        if (!game.player_view(pov,none)) return;
        constexpr float radians = 3.14159265f/32768;
        const float sn = std::sin(pov.rotation.yaw*radians), cs = std::cos(pov.rotation.yaw*radians);
        const float sp = std::sin(pov.rotation.pitch*radians), cp = std::cos(pov.rotation.pitch*radians);
        particles::VisualView view;
        view.camera.origin = pov.location;
        view.camera.axes[0] = {cp*cs,cp*sn,sp}; view.camera.axes[1] = {-sn,cs,0}; view.camera.axes[2] = {-sp*cs,-sp*sn,cp};
        view.aspect = 960.f/544;
        view.tan_half_vertical = std::tan(pov.fov*3.14159265f/360)/view.aspect;
        view.near = 10;
        view.far = 60000;
        view.seconds = game.story().scene.world.time();
        auto& sim = life->pictures();
        if (const auto* me = game.story().scene.world.vm().me_state) sim.pushed_by(me->force_fields.active());
        if (const size_t n = size_t(frame)/150; n < shots_.size()) {
            const auto& s = shots_[n];
            const float a = std::sin(s.yaw), b = std::cos(s.yaw), c = std::sin(s.pitch), d = std::cos(s.pitch);
            view.camera.origin = s.eye;
            view.camera.axes[0] = {d*b,d*a,c}; view.camera.axes[1] = {-a,b,0}; view.camera.axes[2] = {-c*b,-c*a,d};
            view.tan_half_vertical = std::tan(s.fov*3.14159265f/360)*360/640;
            view.aspect = 640.f/360;
            sim.look_from(view);
            sim.advance(commands_);
            if (frame%150 != 149) return;
            sim.build(view,drawn_);
            write_particles(std::string(std::getenv("ME_PARTICLE_SHOTS_OUT"))+"/"+s.name+".particles",view,drawn_);
            const auto stats = sim.stats();
            std::fprintf(stderr,"shot %s: %zu effects, %zu away, %zu alive, %zu refused, %zu batches, %zu quads\n",s.name.c_str(),stats.effects,
                         stats.away,stats.live,stats.shed,drawn_.batches.size(),drawn_.vertices.size()/4);
            return;
        }
        if (!out_ && words_.empty()) return;
        const auto a = instructions();
        sim.look_from(view);
        sim.advance(commands_);
        const auto b = instructions();
        sim.build(view,drawn_);
        const auto c = instructions();
        views_of(view,pov,game.active_zone_index(),frame);
        if (!out_) return;
        const auto s = sim.stats();
        size_t bytes = 0;
        std::set<std::string> seen;
        for (const auto& batch : drawn_.batches)
            if (seen.insert(batch.material->texture).second) bytes += size_of(batch.material->texture);
        const double screen = double(view.width)*view.height;
        half_.make(drawn_,view);
        std::map<std::string,double> now;
        std::set<std::string> added;
        for (const auto& batch : drawn_.batches)
            if (batch.material->look && batch.material->look->add) added.insert(batch.material->key);
        sizes(view,frame);
        for (const auto& batch : drawn_.batches) now[batch.material->key] += batch.pixels/(double(view.width)*view.height);
        for (const auto& [name,screens] : now) {
            auto& c = covered_[name];
            c.add = added.count(name);
            ++c.ticks;
            c.sum += screens;
            if (screens > c.most) c.most = screens, c.at = frame;
        }
        std::fprintf(out_,"%d\t%d\t%zu\t%zu\t%zu\t%zu\t%zu\t%zu\t%zu\t%.4f\t%.1f\t%.1f\t%zu\t%zu\t%.4f\t%.4f\t%.4f\t%zu\n",frame,game.active_zone_index(),commands_.size(),
                     s.effects,s.away,s.live,s.shed,drawn_.batches.size(),drawn_.vertices.size()/4,
                     drawn_.pixels/(double(view.width)*view.height),double(b-a)/1000,double(c-b)/1000,bytes,
                     drawn_.unseen,drawn_.unseen_pixels/(double(view.width)*view.height),
                     half_.before/screen,(half_.small+half_.quads)/screen,half_.parts.size());
    }

private:
    struct Shot { std::string zone, name; Vec3 eye; float yaw = 0, pitch = 0, fov = 90; };
    std::vector<Shot> shots_;
    struct Covered { bool add = false; int ticks = 0, at = 0; double sum = 0, most = 0; };
    std::map<std::string,Covered> covered_;
    std::string looks_;
    std::FILE* sizes_out_ = nullptr;
    void sizes(const particles::VisualView& view, int frame) {
        double added = 0, rest[8] = {};
        const auto dot = [](const Vec3& a, const Vec3& b) { return a.x*b.x+a.y*b.y+a.z*b.z; };
        constexpr float limits[7] = {1.f/32,1.f/16,1.f/8,3.f/16,1.f/4,1.f/2,1.f};
        for (const auto& batch : drawn_.batches)
            for (size_t q = batch.first; q < size_t(batch.first)+batch.count; ++q) {
                float x[4], y[4], low_x = 1, high_x = -1, low_y = 1, high_y = -1;
                for (size_t k = 0; k < 4; ++k) {
                    const Vec3 at = drawn_.vertices[4*q+k].position, d{at.x-view.camera.origin.x,at.y-view.camera.origin.y,at.z-view.camera.origin.z};
                    const float depth = std::fmax(dot(d,view.camera.axes[0]),view.near);
                    x[k] = dot(d,view.camera.axes[1])/(depth*view.tan_half_vertical*view.aspect);
                    y[k] = dot(d,view.camera.axes[2])/(depth*view.tan_half_vertical);
                    low_x = std::fmin(low_x,std::fmax(x[k],-1.f)); high_x = std::fmax(high_x,std::fmin(x[k],1.f));
                    low_y = std::fmin(low_y,std::fmax(y[k],-1.f)); high_y = std::fmax(high_y,std::fmin(y[k],1.f));
                }
                if (!(high_x > low_x && high_y > low_y)) continue;
                const double screens = (high_x-low_x)*(high_y-low_y)/4;
                if (batch.material->look && batch.material->look->add) { added += screens; continue; }
                const float a = std::hypot((x[1]-x[0])*view.aspect,y[1]-y[0])/2, b = std::hypot((x[2]-x[0])*view.aspect,y[2]-y[0])/2;
                rest[std::upper_bound(limits,limits+7,std::fmax(a,b))-limits] += screens;
            }
        std::fprintf(sizes_out_,"%d\t%.4f",frame,added);
        for (const double r : rest) std::fprintf(sizes_out_,"\t%.4f",r);
        std::fprintf(sizes_out_,"\n");
    }
    struct Word { std::string word; int views = 0, last = -1000; };
    std::vector<Word> words_;
    void views_of(const particles::VisualView& view, const PlayerCameraPOV& pov, int zone, int frame) {
        for (auto& w : words_) {
            if (w.views == 8 || frame-w.last < 20) continue;
            size_t quads = 0;
            for (const auto& batch : drawn_.batches) {
                std::string name = batch.material->texture;
                for (auto& c : name) c = char(std::tolower(static_cast<unsigned char>(c)));
                if (name.find(w.word) != std::string::npos) quads += batch.count;
            }
            if (!quads) continue;
            ++w.views;
            w.last = frame;
            const std::string folder = std::getenv("ME_PARTICLE_SHOTS_OUT"), name = w.word+"_"+std::to_string(frame);
            write_particles(folder+"/"+name+".particles",view,drawn_);
            constexpr float radians = 3.14159265f/32768;
            std::ofstream(folder+"/views.tsv",std::ios::app) << 'E' << zone << ' ' << name << ' ' << pov.location.x << ' ' << pov.location.y << ' '
                << pov.location.z << ' ' << pov.rotation.yaw*radians << ' ' << pov.rotation.pitch*radians << ' ' << pov.fov << " 1 2\n";
            std::fprintf(stderr,"view %s: %zu quads of it, %zu in all\n",name.c_str(),quads,drawn_.vertices.size()/4);
        }
    }
    size_t size_of(const std::string& texture) {
        auto& bytes = sizes_[texture];
        std::error_code none;
        if (!bytes) bytes = size_t(std::filesystem::file_size(std::string(std::getenv("ME_PARTICLES"))+"/textures/"+texture,none));
        return bytes;
    }
    static uint64_t instructions() {
#ifdef __APPLE__
        rusage_info_v4 use{};
        proc_pid_rusage(getpid(),RUSAGE_INFO_V4,reinterpret_cast<rusage_info_t*>(&use));
        return use.ri_instructions;
#else
        return 0;
#endif
    }
    std::FILE* out_ = nullptr;
    std::vector<particles::VisualCommand> commands_;
    particles::VisualFrame drawn_;
    particles::HalfPlan half_;
    std::map<std::string,size_t> sizes_;
};
}
