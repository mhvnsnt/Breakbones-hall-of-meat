// Host tool: a character just before and just after every change of level, as
// many pixels tall as on the console.
//
//   me_level_pictures CHARACTERS_DIR MESH CLIP|- RADIUS FOV OUT.ppm
//
// One line per change: the heavier level, the lighter one, then the pixels that
// differ. CLIP gives the pose; "-" keeps the bind pose. RADIUS is the bounds
// that the game measures (me_auto_player writes it with ME_ROUTE_DRAWS=1).
// Texture and one light: enough to compare two shapes, not the game's picture.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <stdexcept>

#include "core/mesh.h"
#include "core/texture.h"
#include "vita/me_mesh_level.h"

using namespace amr;
using namespace amr::vita;

namespace {
constexpr int kWide = 960, kTall = 544, kZoom = 4;
using Color = std::array<float, 3>;

struct Picture {
    int w, h;
    std::vector<Color> pixel;
    std::vector<float> depth;
    std::vector<uint8_t> drawn;
    Picture(int w, int h) : w(w), h(h), pixel(size_t(w * h), {58, 66, 80}), depth(size_t(w * h), 1e9f), drawn(size_t(w * h)) {}
};

using Basis = std::array<Vec3, 3>;  // to the right of the picture, to the camera, up
float dot(Vec3 a, Vec3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
Vec3 cross(Vec3 a, Vec3 b) { return {a.y*b.z - a.z*b.y, a.z*b.x - a.x*b.z, a.x*b.y - a.y*b.x}; }
Vec3 less(Vec3 a, Vec3 b) { return {a.x-b.x, a.y-b.y, a.z-b.z}; }
Vec3 unit(Vec3 a) { const float s = std::sqrt(dot(a, a)); return {a.x/s, a.y/s, a.z/s}; }

struct Level {
    AliceMesh mesh;
    std::vector<Mat4> bones;  // mesh space
    std::vector<AliceDrawVertex> vertices;
    std::vector<std::vector<uint8_t>> texel;  // largest stored mip, RGBA
    std::vector<int> width, height;
};

Level load(const std::string& dir, const std::string& file, const AliceAnim* clip) {
    Level level;
    std::string error;
    if (!load_alice_mesh(file, &level.mesh, &error, BindNormals::Authored)) throw std::runtime_error(error);
    auto& mesh = level.mesh;
    std::vector<BoneXform> pose;
    for (const auto& bone : mesh.bones) pose.push_back(bone.ref);
    if (clip) alice_pose(mesh, *clip, .5f * clip->duration, true, false, &pose);
    for (const auto& bone : mesh.bones) {
        const auto local = mat4_from_xform(pose[size_t(&bone - mesh.bones.data())]);
        level.bones.push_back(bone.parent < 0 ? local : mat4_mul(level.bones[size_t(bone.parent)], local));
    }
    std::vector<Mat4> palette;
    alice_skin_palette(mesh, pose, Mat4{}, &palette);
    alice_skin_vertices(mesh, palette, &level.vertices);
    for (const auto& name : mesh.textures) {
        TextureData data;
        auto& texel = level.texel.emplace_back();
        // A missing texture stays grey.
        const bool ok = read_vita_texture(dir + "/" + name + ".vtex", &data, &error) && !data.mips.empty() &&
                        decode_texture_mip(data.mips[0], data.format, &texel, &error);
        level.width.push_back(ok ? data.mips[0].width : 0);
        level.height.push_back(ok ? data.mips[0].height : 0);
    }
    return level;
}

// A body stands and faces the camera. Anything else shows its two longest sides.
Basis stand(const Level& level) {
    Vec3 left{}, right{}, head{}, hips{};
    int found = 0;
    for (size_t i = 0; i < level.bones.size(); ++i) {
        const Vec3 at = mat4_point(level.bones[i], {0, 0, 0});
        const auto& name = level.mesh.bones[i].name;
        if (name == "LeftArm") left = at, ++found;
        if (name == "RightArm") right = at, ++found;
        if (name == "Head") head = at, ++found;
        if (name == "Hips") hips = at, ++found;
    }
    if (found == 4) {
        // The mesh stands along one axis of its own space.
        const Vec3 rise = less(head, hips);
        const float size[] = {std::abs(rise.x), std::abs(rise.y), std::abs(rise.z)};
        const auto axis = std::max_element(size, size + 3) - size;
        const float sign = (axis == 0 ? rise.x : axis == 1 ? rise.y : rise.z) < 0 ? -1.f : 1.f;
        const Vec3 up{axis == 0 ? sign : 0, axis == 1 ? sign : 0, axis == 2 ? sign : 0};
        const Vec3 front = unit(cross(less(right, left), up));
        return {cross(up, front), front, up};
    }
    const auto& mesh = level.mesh;
    const float size[] = {mesh.bounds_max.x-mesh.bounds_min.x, mesh.bounds_max.y-mesh.bounds_min.y, mesh.bounds_max.z-mesh.bounds_min.z};
    std::array<int, 3> order{0, 1, 2};
    std::sort(order.begin(), order.end(), [&](int a, int b) { return size[a] > size[b]; });
    const auto along = [](int i) { return Vec3{i == 0 ? 1.f : 0.f, i == 1 ? 1.f : 0.f, i == 2 ? 1.f : 0.f}; };
    return {along(order[0]), along(order[2]), along(order[1])};
}

void turn(Level& level, const Basis& basis) {
    for (auto& v : level.vertices) {
        const Vec3 p{v.x, v.y, v.z}, n{v.nx / 127.5f - 1, v.ny / 127.5f - 1, v.nz / 127.5f - 1};
        v.x = dot(p, basis[0]), v.y = dot(p, basis[1]), v.z = dot(p, basis[2]);
        v.nx = pack_normal_unorm8(dot(n, basis[0])), v.ny = pack_normal_unorm8(dot(n, basis[1])), v.nz = pack_normal_unorm8(dot(n, basis[2]));
    }
}

// The camera stands `depth` units in front of `center`.
void draw(const Level& level, Vec3 center, float depth, float screen, Picture& out) {
    const auto& mesh = level.mesh;
    for (const auto& section : mesh.sections) {
        const int texture = section.material >= 0 ? mesh.materials.at(size_t(section.material)).texture : -1;
        for (uint32_t i = section.first_index; i < section.first_index + section.index_count; i += 3) {
            float px[3], py[3], pz[3], u[3], v[3], n[3][3];
            for (int k = 0; k < 3; ++k) {
                const auto& p = level.vertices[mesh.indices[i + size_t(k)]];
                pz[k] = depth - (p.y - center.y);
                px[k] = .5f * float(out.w) + screen * (p.x - center.x) / pz[k];
                py[k] = .5f * float(out.h) - screen * (p.z - center.z) / pz[k];
                u[k] = half_to_float(p.u), v[k] = half_to_float(p.v);
                const uint8_t raw[] = {p.nx, p.ny, p.nz};
                for (int a = 0; a < 3; ++a) n[k][a] = raw[a] / 127.5f - 1;
            }
            const float area = (px[1]-px[0])*(py[2]-py[0]) - (px[2]-px[0])*(py[1]-py[0]);
            if (area == 0) continue;
            const int x0 = std::max(0, int(std::floor(std::min({px[0], px[1], px[2]})))), x1 = std::min(out.w-1, int(std::max({px[0], px[1], px[2]})));
            const int y0 = std::max(0, int(std::floor(std::min({py[0], py[1], py[2]})))), y1 = std::min(out.h-1, int(std::max({py[0], py[1], py[2]})));
            for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) {
                const float sx = float(x) + .5f, sy = float(y) + .5f;
                const float b1 = ((sx-px[0])*(py[2]-py[0]) - (px[2]-px[0])*(sy-py[0])) / area;
                const float b2 = ((px[1]-px[0])*(sy-py[0]) - (sx-px[0])*(py[1]-py[0])) / area;
                const float b[] = {1-b1-b2, b1, b2};
                if (b[0] < 0 || b[1] < 0 || b[2] < 0) continue;
                const float z = 1 / (b[0]/pz[0] + b[1]/pz[1] + b[2]/pz[2]);
                const size_t at = size_t(y * out.w + x);
                if (z >= out.depth[at]) continue;
                out.depth[at] = z;
                out.drawn[at] = 1;
                float tu = 0, tv = 0, normal[3]{};
                for (int k = 0; k < 3; ++k) {
                    const float share = b[k] * z / pz[k];
                    tu += share*u[k], tv += share*v[k];
                    for (int a = 0; a < 3; ++a) normal[a] += share*n[k][a];
                }
                const float size = std::sqrt(normal[0]*normal[0] + normal[1]*normal[1] + normal[2]*normal[2]);
                const float light = .45f + .75f * std::max(0.f, (.4f*normal[0] + .7f*normal[1] + .6f*normal[2]) / std::max(size, 1e-3f));
                Color c{150, 150, 150};
                if (texture >= 0 && level.width[size_t(texture)]) {
                    // The mean of the texels that this pixel covers.
                    const int w = level.width[size_t(texture)], h = level.height[size_t(texture)];
                    const float ta = std::abs((u[1]-u[0])*(v[2]-v[0]) - (u[2]-u[0])*(v[1]-v[0])) * float(w*h);
                    const int reach = std::clamp(int(.5f * std::sqrt(ta / std::abs(area))), 0, 12);
                    const int cx = int(std::floor(tu*float(w))), cy = int(std::floor(tv*float(h)));
                    c = {0, 0, 0};
                    for (int j = -reach; j <= reach; ++j) for (int k = -reach; k <= reach; ++k) {
                        const auto* t = &level.texel[size_t(texture)][4 * size_t(((cy+j)%h+h)%h*w + ((cx+k)%w+w)%w)];
                        for (size_t a = 0; a < 3; ++a) c[a] += t[a];
                    }
                    for (auto& a : c) a /= float((2*reach+1)*(2*reach+1));
                }
                for (auto& a : c) a = std::min(255.f, 1.4f * a * light);
                out.pixel[at] = c;
            }
        }
    }
}
}  // namespace

int main(int argc, char** argv) try {
    if (argc != 7) {
        std::fprintf(stderr, "usage: me_level_pictures CHARACTERS_DIR MESH CLIP|- RADIUS FOV OUT.ppm\n");
        return 2;
    }
    const std::string dir = argv[1], file = dir + "/" + argv[2], clip_name = argv[3];
    const float radius = std::stof(argv[4]), fov = std::stof(argv[5]);
    std::string error;
    AliceAnim clip;
    if (clip_name != "-" && !load_alice_anim(dir + "/" + clip_name, &clip, &error)) throw std::runtime_error(error);
    std::vector<Level> levels;
    std::vector<AliceLevelRule> rules;
    levels.push_back(load(dir, file, clip_name == "-" ? nullptr : &clip));
    for (int i = 1; i < levels[0].mesh.levels; ++i) {
        levels.push_back(load(dir, alice_level_file(file, i), clip_name == "-" ? nullptr : &clip));
        rules.push_back(levels.back().mesh.rule);
    }
    const auto basis = stand(levels[0]);
    for (auto& level : levels) turn(level, basis);
    if (rules.empty()) throw std::runtime_error(file + ": one level only");
    Camera camera;
    camera_set_view(camera, {0, 0, 0}, {0, 0, 0}, fov, float(kWide) / kTall);
    const auto view = LevelView::from(camera, kTall);
    Vec3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
    for (const auto& p : levels[0].vertices) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    const Vec3 center{.5f*(lo.x+hi.x), .5f*(lo.y+hi.y), .5f*(lo.z+hi.z)};
    std::vector<Picture> cells;
    int wide = 0, tall = 0;
    for (size_t i = 0; i < rules.size(); ++i) {
        const float depth = view.screen * radius * .003125f / rules[i].factor;
        const float near = depth * .9995f, far = depth * 1.0005f;
        const auto choice = [&](float d) { return me_choose_level(me_level_size({{d, 0, 0}, radius}, view), int(i), rules.data(), int(rules.size())); };
        if (choice(near) != int(i) || choice(far) != int(i) + 1) throw std::runtime_error("the change is not where the rule puts it");
        const int w = int(view.screen * (hi.x-lo.x) / depth) + 8, h = int(view.screen * (hi.z-lo.z) / depth) + 8;
        Picture a(w, h), b(w, h), d(w, h);
        draw(levels[i], center, near, view.screen, a);
        draw(levels[i + 1], center, far, view.screen, b);
        size_t covered = 0, edge = 0;
        double sum = 0;
        for (size_t p = 0; p < a.pixel.size(); ++p) {
            if (!a.drawn[p] && !b.drawn[p]) continue;
            ++covered;
            edge += a.drawn[p] != b.drawn[p];
            for (size_t c = 0; c < 3; ++c) {
                const float delta = std::abs(a.pixel[p][c] - b.pixel[p][c]);
                d.pixel[p][c] = delta, sum += delta;
            }
        }
        std::printf("%s level %zu to %zu at %.0f units: %zu to %zu vertices, %d pixels tall, outline %.1f %% of the pixels, mean difference %.1f of 255\n",
                    argv[2], i, i + 1, depth, levels[i].vertices.size(), levels[i + 1].vertices.size(), h - 8,
                    100. * double(edge) / double(covered), sum / double(3 * covered));
        for (auto* p : {&a, &b, &d}) cells.push_back(std::move(*p));
        wide = std::max(wide, 3 * w * kZoom), tall += h * kZoom;
    }
    std::vector<uint8_t> image(size_t(wide * tall * 3), 0);
    int top = 0;
    for (size_t i = 0; i < cells.size(); ++i) {
        const auto& cell = cells[i];
        const int left = int(i % 3) * cell.w * kZoom;
        for (int y = 0; y < cell.h * kZoom; ++y) for (int x = 0; x < cell.w * kZoom; ++x)
            for (int c = 0; c < 3; ++c)
                image[size_t(((top + y) * wide + left + x) * 3 + c)] = uint8_t(cell.pixel[size_t(y / kZoom * cell.w + x / kZoom)][size_t(c)]);
        if (i % 3 == 2) top += cell.h * kZoom;
    }
    std::ofstream out(argv[6], std::ios::binary);
    out << "P6\n" << wide << ' ' << tall << "\n255\n";
    out.write(reinterpret_cast<const char*>(image.data()), std::streamsize(image.size()));
    return out ? 0 : 1;
} catch (const std::exception& e) {
    std::fprintf(stderr, "me_level_pictures: %s\n", e.what());
    return 1;
}
