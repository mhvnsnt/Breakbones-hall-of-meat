// The flares of the lens in a picture of me_path_view: the triangles of vita/flare_picture.h with the fragment programs
// tex_flare_f and tex_flare_two_f, and what the GPU of the console counts of their boxes.
#pragma once
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>

#include "me_path_view.h"
#include "vita/flare_picture.h"

namespace amr::me::path_view {
struct FlareScene {
    vita::FlareFile file;
    std::vector<MeFlare> flares;
    std::vector<std::vector<std::array<float, 3>>> roots;  // the first level of each picture, 0 to 1
    double seconds = 0;

    // "FILE SECONDS NAME X Y Z [NAME X Y Z ...]", white and without a cone.
    explicit FlareScene(const std::string& text) {
        std::istringstream in(text);
        std::string path;
        if (!(in >> path >> seconds)) return;
        std::ifstream from(path, std::ios::binary);
        if (!file.read({std::istreambuf_iterator<char>(from), {}})) throw std::runtime_error("no flares in " + path);
        for (MeFlare f; in >> f.look >> f.at.x >> f.at.y >> f.at.z;) {
            if (!file.find(f.look)) throw std::runtime_error("no flare " + f.look);
            flares.push_back(f);
        }
        for (const auto& image : file.images) roots.push_back(decode(image));
    }

    static std::vector<std::array<float, 3>> decode(const vita::FlareImage& image) {
        std::vector<std::array<float, 3>> out(size_t(image.side) * image.side);
        for (int by = 0; by < image.side / 4; ++by) for (int bx = 0; bx < image.side / 4; ++bx) {
            const uint8_t* b = &image.blocks[size_t(by * (image.side / 4) + bx) * 8];
            const int a = b[0] | b[1] << 8, c = b[2] | b[3] << 8;
            const auto colour = [](int v) { return std::array<float, 3>{(v >> 11) / 31.f, (v >> 5 & 63) / 63.f, (v & 31) / 31.f}; };
            const auto p = colour(a), q = colour(c);
            std::array<float, 3> four[4] = {p, q};
            for (size_t k = 0; k < 3; ++k)
                four[2][k] = a > c ? (2 * p[k] + q[k]) / 3 : (p[k] + q[k]) / 2, four[3][k] = a > c ? (p[k] + 2 * q[k]) / 3 : 0;
            const uint32_t bits = b[4] | b[5] << 8 | b[6] << 16 | uint32_t(b[7]) << 24;
            for (int i = 0; i < 16; ++i) out[size_t(by * 4 + i / 4) * image.side + size_t(bx * 4 + i % 4)] = four[bits >> (2 * i) & 3];
        }
        return out;
    }

    float root(int image, float u, float v, size_t channel) const {
        const auto& r = roots[size_t(image)];
        const int side = file.images[size_t(image)].side;
        const float x = std::clamp(u * side - .5f, 0.f, side - 1.f), y = std::clamp(v * side - .5f, 0.f, side - 1.f);
        const int a = std::min(int(x), side - 2), b = std::min(int(y), side - 2);
        const float s = x - a, t = y - b;
        const auto at = [&](int i, int k) { return r[size_t(k) * side + size_t(i)][channel]; };
        return (at(a, b) * (1 - s) + at(a + 1, b) * s) * (1 - t) + (at(a, b + 1) * (1 - s) + at(a + 1, b + 1) * s) * t;
    }

    // Share of the screen where the box is in front of the scene: near and far sides both, as the console and the PC count.
    // `sides`: the near ones alone.
    template<class P> float seen(const vita::FlareView& view, const MeFlare& flare, const P& p, int width, int height, float* sides, float* free) const {
        const auto* look = file.find(flare.look);
        size_t all = 0, near_side = 0, open = 0;
        const float low[3] = {flare.at.x - look->box - view.eye.x, flare.at.y - look->box - view.eye.y, flare.at.z - look->box - view.eye.z};
        const auto &f = view.axes.forward, &r = view.axes.right, &u = view.axes.up;
        for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
            const float a = (2 * (x + .5f) / width - 1) * view.tan_x, b = (1 - 2 * (y + .5f) / height) * view.tan_y;
            const float way[3] = {f.x + r.x * a + u.x * b, f.y + r.y * a + u.y * b, f.z + r.z * a + u.z * b};
            float in = -1e30f, out = 1e30f;
            for (int k = 0; k < 3; ++k) {
                const float d = std::abs(way[k]) < 1e-9f ? 1e-9f : way[k], one = low[k] / d, two = (low[k] + 2 * look->box) / d;
                in = std::max(in, std::min(one, two)), out = std::min(out, std::max(one, two));
            }
            if (in > out || out <= 0) continue;
            const size_t i = size_t(y) * width + size_t(x);
            const float room = p.vertex[i] < 0 ? 1e30f : p.depth[i];
            all += (in > view.znear && in <= room) + (out > view.znear && out <= room);
            near_side += in > view.znear && in <= room;
            open += in > view.znear;
        }
        const float screen = float(width) * height;
        return *sides = near_side / screen, *free = open / screen, all / screen;
    }

    template<class P> void add(const View& v, P& p, int width, int height, float gain, bool tell) const {
        if (flares.empty()) return;
        vita::Camera camera;
        camera.x = v.eye[0], camera.y = v.eye[1], camera.z = v.eye[2], camera.yaw = v.yaw, camera.pitch = v.pitch;
        const float aspect = float(width) / height;
        camera.fov_y = 2 * std::atan(std::tan(v.fov * 3.14159265f / 360) / aspect);
        const vita::FlareView view(camera, aspect);
        vita::FlarePicture picture;
        for (const auto& flare : flares) {
            float sides = 0, open = 0;
            const float share = seen(view, flare, p, width, height, &sides, &open);
            const auto* look = file.find(flare.look);
            if (tell) std::printf("flare %s %s: box %.5f of the screen, near sides %.5f, free %.5f, strength %.3f (near sides %.3f)\n", v.name.c_str(),
                                  flare.look.c_str(), share, sides, open, look->seen(share), look->seen(sides));
            picture.add(file, *look, flare, view, share, seconds, gain);
        }
        size_t drawn = 0;
        std::map<const vita::FlarePicture::Vertex*, size_t> pixels;  // of each square, by its first corner
        for (const auto& batch : picture.batches) for (uint32_t i = batch.first; i < batch.first + batch.count; i += 3) {
            const vita::FlarePicture::Vertex* c[3];
            float x[3], y[3];
            for (int k = 0; k < 3; ++k) {
                c[k] = &picture.vertices[picture.indices[i + uint32_t(k)]];
                x[k] = (c[k]->x + 1) * .5f * width, y[k] = (1 - c[k]->y) * .5f * height;
            }
            const float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
            if (area == 0) continue;
            const int left = std::max(0, int(std::min({x[0], x[1], x[2]}))), right = std::min(width - 1, int(std::max({x[0], x[1], x[2]})));
            const int top = std::max(0, int(std::min({y[0], y[1], y[2]}))), bottom = std::min(height - 1, int(std::max({y[0], y[1], y[2]})));
            for (int py = top; py <= bottom; ++py) for (int px = left; px <= right; ++px) {
                const float a = px + .5f, b = py + .5f;
                const float w1 = ((a - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (b - y[0])) / area;
                const float w2 = ((x[1] - x[0]) * (b - y[0]) - (a - x[0]) * (y[1] - y[0])) / area, w0 = 1 - w1 - w2;
                if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                ++drawn, ++pixels[c[0]];
                std::array<float, 3> light{1, 1, 1};
                for (int k = 0; k < 2; ++k) if (batch.image[k] >= 0) {
                    const auto mix = [&](int uv) { return w0 * c[0]->uv[k][uv] + w1 * c[1]->uv[k][uv] + w2 * c[2]->uv[k][uv]; };
                    // Two pictures: the green of one times the green of the other.
                    for (size_t j = 0; j < 3; ++j) {
                        const float r = root(batch.image[k], mix(0), mix(1), batch.image[1] >= 0 ? 1 : j);
                        light[j] *= r * r;
                    }
                }
                for (int k = 0; k < 3; ++k) p.rgb[(size_t(py) * width + size_t(px)) * 3 + size_t(k)] += std::min(c[0]->light[k] * light[size_t(k)], c[0]->light[3]);
            }
        }
        if (tell) for (const auto& [c, n] : pixels)
            std::printf("flare %s: square %.4f of the screen, light %.4f %.4f %.4f under %.3g\n", v.name.c_str(), double(n) / width / height,
                        c->light[0], c->light[1], c->light[2], c->light[3]);
        if (tell) std::printf("flare %s: %zu vertices, %zu pictures, %.4f screens of pixels\n", v.name.c_str(), picture.vertices.size(),
                              picture.batches.size(), double(drawn) / width / height);
    }
};
}  // namespace amr::me::path_view
