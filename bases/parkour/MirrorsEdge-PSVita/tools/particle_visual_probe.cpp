// Host witness for the cooked W1 particle path. The preview uses the same
// vertices, batch order, atlas frames and blend states as the Vita pass.
#include "core/instance.h"
#include "core/linker.h"
#include "core/particle_life.h"
#include "core/particle_visual.h"
#include "core/texture.h"
#include "vita/skin_workers.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <time.h>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>

using namespace amr;
using namespace amr::particles;

namespace {
double thread_cpu_ms() {
    timespec time{};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID,&time) != 0)
        throw std::runtime_error("thread CPU clock unavailable");
    return double(time.tv_sec)*1000 + double(time.tv_nsec)*1e-6;
}

using RGBA = std::array<float,4>;
struct Image {
    size_t w = 0, h = 0;
    bool rgb_mask = false;
    std::vector<uint8_t> pixels;
};
struct Point { float x, y; };
Point project(Vec3 p, const VisualView& v) {
    return {(.5f+p.y/(2*p.x*v.tan_half_vertical*v.aspect))*float(v.width),
            (.5f-p.z/(2*p.x*v.tan_half_vertical))*float(v.height)};
}
float cross(Point a, Point b, Point c) {
    return (b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x);
}
Point uv(const ParticleVertex& vertex, unsigned tile, const VisualBatch& batch) {
    return {float(tile%batch.columns+(vertex.corner_index()&1u))/batch.columns,
            float(tile/batch.columns+(vertex.corner_index()>>1u))/batch.rows};
}
RGBA tap(const Image& image, Point uv) {
    const size_t x = std::min(image.w-1,size_t(std::clamp(uv.x,0.f,1.f)*image.w));
    const size_t y = std::min(image.h-1,size_t(std::clamp(uv.y,0.f,1.f)*image.h));
    const auto* px = &image.pixels[(y*image.w+x)*4];
    return {px[0]/255.f,px[1]/255.f,px[2]/255.f,px[3]/255.f};
}

void preview(const VisualFrame& frame, const VisualView& view,
             const std::string& textures, const std::string& output, bool legacy_additive = false) {
    std::map<std::string,Image> images;
    std::vector<RGBA> pixels(size_t(view.width)*view.height,{.31f,.32f,.34f,1});
    for (const auto& batch : frame.batches) {
        const auto& texture = batch.material->texture;
        auto& image = images[texture];
        if (!image.w) {
            TextureData data;
            std::string why;
            if (!read_vita_texture(textures+"/"+texture,&data,&why) || data.mips.empty() ||
                !decode_texture_mip(data.mips.front(),data.format,&image.pixels,&why))
                throw std::runtime_error(texture+": "+why);
            image.rgb_mask = data.format == TextureFormat::DXT1 || data.format == TextureFormat::G8;
            image.w = size_t(data.mips.front().width);
            image.h = size_t(data.mips.front().height);
        }
        for (size_t i = batch.first; i < batch.first+batch.count; ++i) {
            const ParticleVertex* q = &frame.vertices[4*i];
            Point p[4];
            for (size_t k = 0; k < 4; ++k) {
                if (q[k].first >= batch.columns*batch.rows || q[k].second >= batch.columns*batch.rows)
                    throw std::runtime_error("invalid particle vertex");
                p[k] = project(q[k].position,view);
                if (!std::isfinite(p[k].x) || !std::isfinite(p[k].y))
                    throw std::runtime_error("nonfinite projected sprite");
            }

            const auto low = [](float a, float b, float c, float d, unsigned edge) {
                return int(std::clamp(std::floor(std::min({a,b,c,d})),0.f,float(edge)));
            };
            const auto high = [](float a, float b, float c, float d, unsigned edge) {
                return int(std::clamp(std::ceil(std::max({a,b,c,d})),0.f,float(edge)));
            };
            for (int y = low(p[0].y,p[1].y,p[2].y,p[3].y,view.height);
                 y < high(p[0].y,p[1].y,p[2].y,p[3].y,view.height); ++y) {
                for (int x = low(p[0].x,p[1].x,p[2].x,p[3].x,view.width);
                     x < high(p[0].x,p[1].x,p[2].x,p[3].x,view.width); ++x) {
                    const Point at{float(x)+.5f,float(y)+.5f};
                    constexpr size_t triangles[][3] = {{0,1,2},{2,1,3}};
                    const size_t* triangle = nullptr;
                    float weights[3];
                    for (const auto& t : triangles) {
                        const float area = cross(p[t[0]],p[t[1]],p[t[2]]);
                        if (std::fabs(area) < 1e-6f) continue;
                        weights[1] = cross(p[t[0]],at,p[t[2]])/area;
                        weights[2] = cross(p[t[0]],p[t[1]],at)/area;
                        weights[0] = 1-weights[1]-weights[2];
                        if (*std::min_element(weights,weights+3) >= 0) { triangle = t; break; }
                    }
                    if (!triangle) continue;
                    Point first{}, second{};
                    RGBA tint{};
                    float weight = 0;
                    for (size_t j = 0; j < 3; ++j) {
                        const auto& vertex = q[triangle[j]];
                        const float w = weights[j];
                        const auto a = uv(vertex,vertex.first,batch), b = uv(vertex,vertex.second,batch);
                        first.x += a.x*w; first.y += a.y*w;
                        second.x += b.x*w; second.y += b.y*w;
                        for (size_t k = 0; k < 4; ++k)
                            tint[k] += vertex.rgba[k]*w*(k<3 ? vertex.rgb_scale() : 1.f)/255.f;
                        weight += vertex.blend*w/255.f;
                    }
                    auto src = tap(image,first);
                    if (batch.two_tap) {
                        auto b = tap(image,second);
                        for (size_t k = 0; k < 4; ++k) src[k] += (b[k]-src[k])*weight;
                    }
                    if (image.rgb_mask && batch.material->blend != VisualBlend::Additive)
                        src[3] *= std::max({src[0],src[1],src[2]});
                    const float opacity = batch.material->blend == VisualBlend::Additive && !legacy_additive
                        ? tint[3] : src[3]*tint[3];
                    for (size_t k = 0; k < 3; ++k) src[k] *= tint[k];
                    auto& dst = pixels[size_t(y)*view.width+size_t(x)];
                    for (size_t k = 0; k < 3; ++k) {
                        switch (batch.material->blend) {
                        case VisualBlend::Translucent: dst[k] = dst[k]*(1-opacity) + std::min(src[k]*opacity,1.f); break;
                        case VisualBlend::Additive: dst[k] += src[k]*opacity; break;
                        case VisualBlend::Modulate: dst[k] *= 1+(src[k]-1)*opacity; break;
                        }
                        dst[k] = std::clamp(dst[k],0.f,1.f);
                    }
                }
            }
        }
    }
    std::ofstream out(output,std::ios::binary);
    out << "P6\n" << view.width << ' ' << view.height << "\n255\n";
    for (const auto& p : pixels)
        for (size_t k = 0; k < 3; ++k) out.put(char(uint8_t(p[k]*255.f+.5f)));
    if (!out) throw std::runtime_error("cannot write "+output);
}

void slash_swatches(const std::string& textures, const std::string& output) {
    // Isolate the authored Lv01 additive binding in both blend models.
    const VisualMaterial slash{"VorpalBlade.SlashCore.Lv01","AliceGame/44219.vtex",
                               VisualBlend::Additive,false};
    VisualView view;
    view.width = 352;
    view.height = 144;
    view.aspect = float(view.width)/view.height;
    VisualFrame frame;
    frame.vertices = {
        {{120,-250,45},{255,255,255,255},0,0,0,0},
        {{120, 250,45},{255,255,255,255},0,0,1,0},
        {{120,-250,-45},{255,255,255,255},0,0,2,0},
        {{120, 250,-45},{255,255,255,255},0,0,3,0},
    };
    frame.batches.push_back({&slash,0,1,1,1,false});
    preview(frame,view,textures,output+"-slash-before.ppm",true);
    preview(frame,view,textures,output+"-slash-after.ppm");
}

uint32_t find_template(const apt::Image& image, const std::string& name) {
    for (uint32_t i = 1; i <= image.count(apt::Templates); ++i) {
        Reader r = image.record(apt::Templates,i);
        r.u32();
        if (image.string(r.u32()) == name) return i;
    }
    throw std::runtime_error("missing template "+name);
}

VisualCommand at(VisualAction action, unsigned id, unsigned generation) {
    VisualCommand command{};
    command.action = action;
    command.component = id;
    command.generation = generation;
    return command;
}

std::shared_ptr<const apt::Image> open_image(const std::string& packages, const std::string& images,
                                             const std::string& owner) {
    std::string error;
    auto package = Package::load_file(packages+"/"+owner+".upk",&error);
    if (!package) throw std::runtime_error(error);
    auto image = std::make_shared<apt::Image>();
    if (!image->open(images+"/"+owner+".apt",*package,&error)) throw std::runtime_error(error);
    return image;
}

void trail_preview(const std::string& packages, const std::string& images,
                   const std::string& output, const VisualView& view,
                   const std::shared_ptr<const apt::Image>& alice,
                   const std::shared_ptr<const apt::Image>& grunt) {
    Linker linker;
    for (const char* name : {"Core","Engine","AliceGame"}) {
        std::string error;
        auto package = Package::load_file(packages+"/"+name+".upk",&error);
        if (!package) throw std::runtime_error(error);
        linker.add_package(std::move(package));
    }
    if (!linker.link() || !instantiate_all(linker,nullptr))
        throw std::runtime_error("could not load blade notify");
    auto* notify = linker.find("CH_Alice.AS_AliceW_Combat_MB.AnimSequence_126.AnimNotify_Trails_0");
    auto samples = std::make_shared<const TrailSamples>(load_anim_trail_samples(notify,.51f-.39f));
    if (samples->size() != 9) throw std::runtime_error("expected nine cooked blade samples");
    const auto blade_id = find_template(*alice,"FX_Wpn_VorpalBlade.Lv01.P_VB_BladeTrail_Lv01");
    const auto ink_id = find_template(*grunt,"FX_NPC_DoomGrunt.P_NPC_Grunt_InkTrail_dot2");
    VisualSimulator sim;
    VisualFrame frame;
    auto blade = at(VisualAction::TrailWindow,1,0);
    blade.image = alice;
    blade.template_id = blade_id;
    // Look down slightly onto the blade's swept surface. These are the
    // authored edge pairs from the first combo clip, staged in the view.
    blade.pose.origin = {360,0,-88};
    blade.pose.axes[0] = {.8f,0,.6f};
    blade.pose.axes[2] = {-.6f,0,.8f};
    float previous = -.01f;
    for (int tick = 0; tick < 4; ++tick) {
        const float to = std::min(float(tick+1)/30.f,.51f-.39f);
        blade.window = {samples,previous,to,tick==0};
        auto clock = at(VisualAction::TrailTick,0,0);
        clock.dt = 1.f/30;
        sim.advance({clock,blade});
        previous = to;
    }
    sim.build(view,frame);
    if (sim.stats().swing_samples != 9 || frame.batches.size() != 3)
        throw std::runtime_error("blade preview expected nine samples and three layers, got "+
            std::to_string(sim.stats().swing_samples)+" samples and "+std::to_string(frame.batches.size())+" layers");
    preview(frame,view,images+"/textures",output+"-blade.ppm");
    for (const auto& batch : frame.batches)
        std::cout << "blade layer " << batch.material->key << " segments " << batch.count << '\n';

    VisualSimulator ink;
    auto activate = at(VisualAction::Activate,1,1);
    activate.image = grunt;
    activate.template_id = ink_id;
    ink.advance({activate});
    for (int tick = 0; tick <= 15; ++tick) {
        auto step = at(VisualAction::Step,1,1);
        step.dt = 1.f/60;
        const float angle = float(tick)*.19f;
        step.pose.origin = {355+95*std::cos(angle),-188+float(tick)*25,14*std::sin(angle)-35};
        step.pose.axes[0] = {0,1,0};
        step.pose.axes[1] = {-1,0,0};
        ink.advance({step});
    }
    ink.build(view,frame);
    const auto ink_program = decode(*grunt,ink_id,true);
    const auto& ink_material = ink_program.slots.front().lods.front().visual->material;
    size_t trail_quads = 0;
    for (const auto& batch : frame.batches)
        if (batch.material->key == ink_material.key) trail_quads += batch.count;
    if (!trail_quads) throw std::runtime_error("ink trail produced no segments");
    frame.batches.erase(std::remove_if(frame.batches.begin(),frame.batches.end(),[&](const auto& batch) {
        return batch.material->key != ink_material.key;
    }),frame.batches.end());
    preview(frame,view,images+"/textures",output+"-ink.ppm");
    std::cout << "Grunt ink segments " << trail_quads << '\n';
}
} // namespace

int main(int argc, char** argv) try {
    if (argc != 4) {
        std::cerr << "usage: amr_particle_visual_probe PACKAGE_DIR APT_DIR OUTPUT_PREFIX|--benchmark\n";
        return 2;
    }
    const std::string images = argv[2], output = argv[3];
    const bool benchmark_only = output == "--benchmark";
    if (!benchmark_only) slash_swatches(images+"/textures",output);
    const char* owners[] = {"Chapter1_W1_VoT_05_NPC", "Chapter1_W1_VoT_05_NPC", "AliceGame"};
    const char* effects[] = {"FX_NPC_DoomGrunt.P_NPC_Grunt_SmokeMain_Inter",
                             "FX_NPC_DoomGrunt.P_miniG_BodySprayDeath",
                             "FX_NPC_DoomGrunt.P_NPC_miniGrunt_Dmg_01"};
    std::map<std::string,std::shared_ptr<const apt::Image>> loaded;
    std::shared_ptr<const apt::Image> images_for_effect[3];
    uint32_t ids[3];
    for (size_t i = 0; i < 3; ++i) {
        auto& image = loaded[owners[i]];
        if (!image) image = open_image(argv[1],images,owners[i]);
        images_for_effect[i] = image;
        ids[i] = find_template(*image,effects[i]);
    }

    VisualView view;
    view.width = 720;
    view.height = 384;
    view.aspect = float(view.width)/view.height;
    view.tan_half_vertical = .5f;
    if (!benchmark_only) trail_preview(argv[1],images,output,view,loaded.at("AliceGame"),
                  loaded.at("Chapter1_W1_VoT_05_NPC"));
    for (unsigned lanes : {1u,2u}) {
        amr::vita::SkinWorkers workers(lanes);
        VisualSimulator sim;
        VisualFrame frame;
        std::vector<VisualCommand> commands;
        size_t peak = 0, captured = 0;
        double total = 0, advance_cpu = 0, build_cpu = 0, fight_cpu = 0;
        size_t quads = 0, batches = 0;
        size_t fight_ticks = 0;
        constexpr unsigned ticks = 510;
        for (unsigned t = 0; t < ticks; ++t) {
            commands.clear();
            const unsigned generation = t/60+1;
            // Use the three effects at nine placements for the preview.
            // Repeat them for a fight-sized live-record workload.
            const unsigned instances = t < 60 ? 9 : 90;
            for (unsigned i = 0; i < instances; ++i) {
                if (t%60==0) {
                    auto& c = commands.emplace_back(at(VisualAction::Activate,i,generation));
                    c.image = images_for_effect[i%3];
                    c.template_id = ids[i%3];
                }
                auto& c = commands.emplace_back(at(VisualAction::Step,i,generation));
                c.dt = 1.f/30;
                c.pose.origin = {450.f+float((i/3)%3)*40.f,float(int(i%3)-1)*220.f,-35.f};
            }
            const auto start = std::chrono::steady_clock::now();
            const double cpu_start = thread_cpu_ms();
            sim.advance(commands,[&](const auto& a, const auto& b) { workers.run_auxiliary(a,b); });
            const double cpu_advanced = thread_cpu_ms();
            sim.build(view,frame);
            const double cpu_built = thread_cpu_ms();
            const double ms = std::chrono::duration<double,std::milli>(
                std::chrono::steady_clock::now()-start).count();
            const size_t live = sim.stats().live;
            peak = std::max(peak,live);
            if (t >= 60) {
                total += ms;
                advance_cpu += cpu_advanced-cpu_start;
                build_cpu += cpu_built-cpu_advanced;
                quads += frame.vertices.size()/4;
                batches += frame.batches.size();
                if (live >= 350 && live <= 600) { fight_cpu += cpu_built-cpu_start; ++fight_ticks; }
            }
            if (!benchmark_only && t == 12 && lanes == 1) {
                captured = frame.vertices.size()/4;
                if (!captured || !frame.pixels) throw std::runtime_error("empty W1 preview");
                preview(frame,view,images+"/textures",output+"-frame12.ppm");
                std::ofstream out(output+"-frame12.tsv");
                out << "texture\tquads\tcolumns\trows\ttwo_tap\n";
                for (const auto& batch : frame.batches)
                    out << batch.material->texture << '\t' << batch.count << '\t' << batch.columns
                        << '\t' << batch.rows << '\t' << batch.two_tap << '\n';
            }
        }
        std::cout << "W1 visual workers=" << lanes << " peak_live=" << peak
                  << " mean_ms=" << total/(ticks-60)
                  << " fight_ticks=" << fight_ticks
                  << " advance_cpu_ms=" << advance_cpu/(ticks-60)
                  << " build_cpu_ms=" << build_cpu/(ticks-60)
                  << " thread_cpu_ms=" << (advance_cpu+build_cpu)/(ticks-60)
                  << " fight_cpu_ms=" << (fight_ticks ? fight_cpu/fight_ticks : 0)
                  << " quads=" << double(quads)/(ticks-60)
                  << " batches=" << double(batches)/(ticks-60)
                  << " captured_quads=" << captured << '\n';
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
