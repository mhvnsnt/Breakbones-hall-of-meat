#pragma once
// The particles of one moment as a file, and drawn over a picture of tools/me_path_view.h with the sums of the console
// (shaders/particle_look_v.cg and its fragment programs). The file is text:
//   camera X Y Z
//   batch FIRST COUNT COLUMNS ROWS TWO PEAK MESH PICTURE NEXT BLEND, then the line of the look (core/particle_look.h)
//   v X Y Z R G B A FIRST SECOND CORNER BLEND
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/particle_look.h"
#include "core/particle_visual.h"
#include "me_path_view.h"

namespace amr::me {
inline void write_particles(const std::string& file, const particles::VisualView& view, const particles::VisualFrame& frame) {
    std::FILE* out = std::fopen(file.c_str(),"w");
    if (!out) throw std::runtime_error("cannot write " + file);
    const auto& eye = view.camera.origin;
    std::fprintf(out,"camera %.9g %.9g %.9g\n",double(eye.x),double(eye.y),double(eye.z));
    for (const auto& b : frame.batches)
        if (b.material->look)
            std::fprintf(out,"batch %u %u %u %u %d %.9g %d %u %u %.9g %s\n",b.first,b.count,b.columns,b.rows,b.two_tap,double(b.peak),b.mesh,
                         b.flip.first,b.flip.second,double(b.flip.blend),particles::look_line(b.material->texture,*b.material->look).c_str());
    for (const auto& v : frame.vertices)
        std::fprintf(out,"v %.9g %.9g %.9g %u %u %u %u %u %u %u %u\n",double(v.position.x),double(v.position.y),double(v.position.z),
                     v.rgba[0],v.rgba[1],v.rgba[2],v.rgba[3],v.first,v.second,v.corner,v.blend);
    std::fclose(out);
}

class ParticlePicture {
public:
    ParticlePicture(const std::string& file, const std::string& textures) {
        std::ifstream in(file);
        if (!in) throw std::runtime_error("cannot open " + file);
        for (std::string line; std::getline(in,line);) {
            std::istringstream row(line);
            std::string word;
            row >> word;
            if (word == "batch") {
                Batch b;
                row >> b.first >> b.count >> b.columns >> b.rows >> b.two >> b.peak >> b.mesh >> b.at >> b.next >> b.blend;
                std::string rest, name, why;
                std::getline(row >> std::ws,rest);
                if (!particles::read_look(rest,&name,&b.look)) throw std::runtime_error(file + ": bad look: " + rest);
                auto& chain = chains_[b.look.texture];
                TextureData data;
                if (chain.levels.empty() && (!read_vita_texture(textures + "/" + b.look.texture,&data,&why) || !path_view::read_chain(data,&chain,&why)))
                    throw std::runtime_error(b.look.texture + ": " + why);
                b.chain = &chain;
                batches_.push_back(b);
            } else if (word == "v") {
                Vertex v;
                row >> v.at[0] >> v.at[1] >> v.at[2];
                for (int& i : v.bytes) row >> i;
                if (!row) throw std::runtime_error(file + ": bad vertex");
                vertices_.push_back(v);
            }
        }
    }
    size_t quads() const { return vertices_.size() / 4; }

    void over(const path_view::View& view, path_view::Picture& p) const {
        const float tx = std::tan(view.fov * 3.14159265f / 360), ty = tx * p.h / p.w;
        const float cy = std::cos(view.yaw), sy = std::sin(view.yaw), cp = std::cos(view.pitch), sp = std::sin(view.pitch);
        const float fwd[3] = {cy * cp, sy * cp, sp}, right[3] = {-sy, cy, 0}, up[3] = {-cy * sp, -sy * sp, cp};
        for (const auto& b : batches_)
            for (uint32_t q = b.first; q < b.first + b.count; ++q)
                for (const auto& half : {std::array{0, 1, 2}, std::array{2, 1, 3}}) {
                    Corner c[3];
                    bool near = false;
                    for (int k = 0; k < 3; ++k) {
                        const auto& v = vertices_.at(size_t(q) * 4 + size_t(half[size_t(k)]));
                        const float d[3] = {v.at[0] - view.eye[0], v.at[1] - view.eye[1], v.at[2] - view.eye[2]};
                        const auto along = [&](const float a[3]) { return d[0] * a[0] + d[1] * a[1] + d[2] * a[2]; };
                        c[k] = corner_of(b, v);
                        c[k].z = along(fwd);
                        near |= c[k].z < 10;
                        c[k].x = (along(right) / (tx * c[k].z) * .5f + .5f) * float(p.w);
                        c[k].y = (.5f - along(up) / (ty * c[k].z) * .5f) * float(p.h);
                    }
                    if (!near) triangle(b, c, p);
                }
    }

private:
    struct Vertex { float at[3]; int bytes[8]; };
    struct Batch {
        uint32_t first = 0, count = 0;
        int columns = 1, rows = 1, two = 0, mesh = 0, at = 0, next = 0;
        float peak = 1, blend = 0;
        particles::Look look;
        const path_view::Chain* chain = nullptr;
    };
    struct Corner { float x, y, z, uv[4], blend, scale, offset, tint[3]; };  // uv: of the first picture, of the second

    // What the vertex program gives.
    static Corner corner_of(const Batch& b, const Vertex& v) {
        Corner c{};
        const int exponent = v.bytes[6] / 4, k = v.bytes[6] % 4;
        float at[2] = {float(k & 1), float(k >> 1)};
        int cell[2] = {v.bytes[4], v.bytes[5]};
        c.blend = float(v.bytes[7]) / 255;
        if (b.mesh) {
            for (int i = 0; i < 2; ++i) at[i] = float(v.bytes[4 + i]) / 255 * (b.columns > 1 ? 126 / 128.f : 1.f) + (b.columns > 1 ? 1 / 128.f : 0.f);
            cell[0] = b.at, cell[1] = b.next, c.blend = b.blend;
        }
        for (int i = 0; i < 2; ++i) {
            c.uv[i * 2] = (float(cell[i] % b.columns) + at[0]) / float(b.columns);
            c.uv[i * 2 + 1] = (float(cell[i] / b.columns) + at[1]) / float(b.rows);
        }
        const auto steps = particles::cover_steps(b.look, b.peak);
        const float a = float(v.bytes[3]) / 255;
        c.scale = (steps[1] > 0 ? 1 - a * a : a) * steps[0] * steps[2];
        c.offset = steps[3] - steps[1] * a * (1 - a) * steps[2];
        for (int i = 0; i < 3; ++i) c.tint[i] = float(v.bytes[i]) / 255 * float(1 << exponent);
        return c;
    }

    void triangle(const Batch& b, const Corner c[3], path_view::Picture& p) const {
        const float area = (c[1].x - c[0].x) * (c[2].y - c[0].y) - (c[2].x - c[0].x) * (c[1].y - c[0].y);
        if (std::fabs(area) < 1e-6f) return;
        const auto range = [&](float Corner::*axis, int most) {
            const auto [low, high] = std::minmax({c[0].*axis, c[1].*axis, c[2].*axis});
            return std::pair{std::max(0, int(std::floor(low))), std::min(most - 1, int(std::ceil(high)))};
        };
        const auto [x0, x1] = range(&Corner::x, p.w);
        const auto [y0, y1] = range(&Corner::y, p.h);
        const auto weights = [&](float x, float y, float w[3]) {  // over the depth, as the GPU interpolates
            float sum = 0;
            bool inside = true;
            for (int k = 0; k < 3; ++k) {
                const auto &m = c[(k + 1) % 3], &n = c[(k + 2) % 3];
                const float e = ((n.x - m.x) * (y - m.y) - (n.y - m.y) * (x - m.x)) / area;
                // An edge that two triangles share belongs to one of them.
                inside &= e > 0 || (e == 0 && (m.y > n.y || (m.y == n.y && m.x > n.x)));
                w[k] = e / c[k].z;
                sum += w[k];
            }
            for (int k = 0; k < 3; ++k) w[k] /= sum;
            return inside;
        };
        for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) {
            float w[3];
            if (!weights(float(x) + .5f, float(y) + .5f, w)) continue;
            const auto mix = [&](const float w3[3], const auto& of) { return of(c[0]) * w3[0] + of(c[1]) * w3[1] + of(c[2]) * w3[2]; };
            const size_t i = size_t(y) * size_t(p.w) + size_t(x);
            if (mix(w, [](const Corner& k) { return k.z; }) > p.depth[i]) continue;
            float wx[3], wy[3], texel[4]{};
            weights(float(x) + 1.5f, float(y) + .5f, wx);
            weights(float(x) + .5f, float(y) + 1.5f, wy);
            const float blend = b.two ? mix(w, [](const Corner& k) { return k.blend; }) : 0;
            for (int t = 0; t < 1 + b.two; ++t) {
                const auto u = [t](const Corner& k) { return k.uv[t * 2]; };
                const auto v = [t](const Corner& k) { return k.uv[t * 2 + 1]; };
                const float shrink = float(p.w) / 960;  // the console has more pixels, so it takes a finer mip
                const float du[2] = {(mix(wx, u) - mix(w, u)) * shrink, (mix(wy, u) - mix(w, u)) * shrink};
                const float dv[2] = {(mix(wx, v) - mix(w, v)) * shrink, (mix(wy, v) - mix(w, v)) * shrink};
                float one[4];
                b.chain->sample(mix(w, u), mix(w, v), du, dv, one);
                for (int k = 0; k < 4; ++k) texel[k] += one[k] * (t ? blend : 1 - blend);
            }
            const auto& l = b.look;
            float* const frame = &p.rgb[i * 3];
            const particles::Look::Rgb behind{frame[0], frame[1], frame[2]};
            float a = std::clamp(texel[3] * mix(w, [](const Corner& k) { return k.scale; }) + mix(w, [](const Corner& k) { return k.offset; }), 0.f, 1.f);
            a = std::clamp(a * (l.opacity + l.opacity_behind * particles::brightness(behind)), 0.f, 1.f);
            for (int k = 0; k < 3; ++k) {
                const float tint = mix(w, [k](const Corner& j) { return j.tint[k]; }), light = texel[k] * texel[k];
                const float own = light * l.picture[size_t(k)] * (l.tint_picture ? tint : 1.f);
                const float through = light * l.picture_behind * (l.tint_picture ? tint : 1.f) + l.behind[size_t(k)] * (l.tint_behind ? tint : 1.f);
                frame[k] = behind[size_t(k)] * (l.add ? 1 : 1 - a) + a * (own + behind[size_t(k)] * through);
            }
        }
    }

    std::map<std::string, path_view::Chain> chains_;
    std::vector<Batch> batches_;
    std::vector<Vertex> vertices_;
};
}
