// docs/engine/rule-people-shadows.md
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <vector>

#include "test.h"
#include "vita/body_shadow.h"
#include "vita/camera.h"

using namespace amr;
using namespace amr::vita;

namespace {
Vec3 unit(float x, float y, float z) {
    const float l = std::sqrt(x*x + y*y + z*z);
    return {x/l, y/l, z/l};
}
struct Clip { double x, y, z, w; };
Clip through(const float m[16], const Vec3& p) {
    const auto one = [&](int k) { return double(p.x)*m[k] + double(p.y)*m[4+k] + double(p.z)*m[8+k] + m[12+k]; };
    return {one(0), one(1), one(2), one(3)};
}
double height(const float plane[4], const Vec3& p) { return double(plane[0])*p.x + double(plane[1])*p.y + double(plane[2])*p.z - plane[3]; }

struct Scene {
    Vec3 eye{-8986, -2061, 7303};
    float wvp[16];
    BodyShadow shadow;
    explicit Scene(Vec3 normal = {0, 0, 1}, Vec3 towards = unit(.4f, -.3f, .8f)) {
        Camera camera;
        camera_set_view(camera, eye, {-5000, 16384, 0}, 90, 960.f/544);
        camera_view_projection(camera, 960.f/544, wvp);
        const Vec3 foot{eye.x + 60, eye.y + 500, eye.z - 160};
        const float plane[4] = {normal.x, normal.y, normal.z, normal.x*foot.x + normal.y*foot.y + normal.z*foot.z};
        ShadowShade shade{true, towards, {.5f, .6f, .7f}};
        shadow = body_shadow(shade, {{foot.x, foot.y, foot.z + 90}, 100}, 8, 1, plane, 200);
    }
};
}  // namespace

// The number of the strength, for a sun and a sky, and for a room without either.
TEST(body_shadow_is_as_dark_as_the_light_with_a_direction) {
    const float sun[3] = {3, 2, 1}, sky[3] = {1, 1, 2}, least[3] = {.15f, .15f, .15f};
    LightSphere s;
    s.lamp({0, 0, 1}, least);
    auto shade = shadow_shade(s);
    CHECK(shade.any);
    CHECK_NEAR(shade.towards.z, 1.f, 1e-5f);
    for (float x : shade.left) CHECK_NEAR(x, 0.f, 1e-3f);  // nothing else in it: black
    CHECK(!shadow_shade({}).any);
    // An even sky: half of the PC's own number comes from the lamp of its main direction, so compare with the two steps.
    s = {};
    const Vec3 d = unit(1, 2, 2);
    s.lamp(d, sun);
    s.sky(sky, sky);
    shade = shadow_shade(s);
    CHECK_NEAR(shade.towards.x*d.x + shade.towards.y*d.y + shade.towards.z*d.z, 1.f, 1e-5f);
    LightSphere rest;
    const auto lamp = s.main_lamp(&rest);
    for (int k = 0; k < 3; ++k) {
        float even[3] = {}, mean = 0;  // the mean over the six sides is the part without a direction
        for (const Vec3 n : {Vec3{1,0,0}, Vec3{-1,0,0}, Vec3{0,1,0}, Vec3{0,-1,0}, Vec3{0,0,1}, Vec3{0,0,-1}}) {
            rest.value(n, even);
            mean += even[k]/6;
        }
        CHECK_NEAR(shade.left[k], 4*mean/(4*mean + lamp.color[k]), 1e-4f);
        CHECK(shade.left[k] > .3f && shade.left[k] < 1);
    }
    CHECK(shade.left[2] > shade.left[1] && shade.left[1] > shade.left[0]);
}

// Shares of the table in needs-readonly/spec-screen.md: 5, 10, 20 and 30 m for a radius of 100 in 960 pixels at 90 degrees.
TEST(body_shadow_ends_where_the_one_of_the_pc_does) {
    const float plane[4] = {0, 0, 1, 0};
    const ShadowShade black{true, {0, 0, 1}, {0, 0, 0}};
    const NpcSphere body{{0, 0, 90}, 100};
    const float far = std::sqrt(1 - 8.9f*8.9f/121);
    for (const auto [metres, share] : {std::pair{5.f, .694f}, {10.f, .579f}, {20.f, .437f}}) {
        const auto s = body_shadow(black, body, 8, 1, plane, 480*100/(metres*100));
        CHECK(s.on);
        CHECK_NEAR(1 - s.frame[0]*s.frame[0], share*far, 2e-3f);
    }
    CHECK(!body_shadow(black, body, 8, 1, plane, 16).on);
    CHECK(!body_shadow(black, {{0, 0, 310}, 100}, 8, 1, plane, 100).on);          // in the air, over 3 radii
    CHECK(!body_shadow({true, unit(1, 0, .2f), {}}, body, 8, 1, plane, 100).on);  // a low sun: the floor is too far along it
    CHECK(!body_shadow({true, {0, 0, -1}, {}}, body, 8, 1, plane, 100).on);       // light from below
    CHECK(!body_shadow({}, body, 8, 1, plane, 100).on);
}

TEST(body_shadow_falls_on_the_floor_and_every_lift_covers_the_same_pixels) {
    int points = 0;
    double most = 0;
    for (const Vec3 normal : {Vec3{0, 0, 1}, unit(.2f, .1f, 1)}) {
        const Scene s(normal);
        CHECK(s.shadow.on);
        float flat[16], low[16], high[16];
        CHECK(press_body(s.shadow, s.wvp, s.eye, 0, flat));
        CHECK(press_body(s.shadow, s.wvp, s.eye, -kShadowSlack, low));
        CHECK(press_body(s.shadow, s.wvp, s.eye, kShadowSlack, high));
        for (int i = 0; i < 400; ++i) {
            const Vec3 p{s.eye.x + 60 + float(i*37 % 80 - 40), s.eye.y + 500 + float(i*53 % 60 - 30), s.eye.z - 160 + float(i*71 % 180)};
            // The same by hand: along the ray of the light down to the plane.
            const auto& l = s.shadow.light;
            const double a = height(s.shadow.plane, l), b = height(s.shadow.plane, p), t = a/(a-b);
            const Vec3 q{float(l.x + (p.x-l.x)*t), float(l.y + (p.y-l.y)*t), float(l.z + (p.z-l.z)*t)};
            const auto want = through(s.wvp, q), got = through(flat, p);
            CHECK(got.w > 0);
            const double px = std::hypot((got.x/got.w - want.x/want.w)*480, (got.y/got.w - want.y/want.w)*272);
            most = std::max(most, px);
            CHECK(px < .05);
            CHECK(std::abs(got.z/got.w - want.z/want.w) < 1e-5);
            for (const auto& [m, lift] : {std::pair{low, -kShadowSlack}, std::pair{high, kShadowSlack}}) {
                const auto c = through(m, p);
                CHECK(std::abs(c.x/c.w - got.x/got.w) < 1e-5 && std::abs(c.y/c.w - got.y/got.w) < 1e-5);
                // The point of the lifted plane on the same ray of the eye.
                const double e = height(s.shadow.plane, s.eye), u = (e - lift)/e;
                const Vec3 r{float(s.eye.x + (q.x-s.eye.x)*u), float(s.eye.y + (q.y-s.eye.y)*u), float(s.eye.z + (q.z-s.eye.z)*u)};
                const auto z = through(s.wvp, r);
                CHECK(std::abs(c.z/c.w - z.z/z.w) < 1e-5);
            }
            ++points;
        }
    }
    std::printf("    %d points, at most %.4f pixels away\n", points, most);
    const Scene s;
    float out[16];
    CHECK(!press_body(s.shadow, s.wvp, {s.eye.x, s.eye.y, s.eye.z - 200}, kShadowSlack, out));  // from below the floor
}

// The two tests of the depth, as Renderer::draw_body_shadows sets them, for surfaces in the way of the shadow.
TEST(body_shadow_colours_the_floor_alone) {
    const Scene s;
    float low[16], high[16];
    CHECK(press_body(s.shadow, s.wvp, s.eye, -kShadowSlack, low) && press_body(s.shadow, s.wvp, s.eye, kShadowSlack, high));
    int seen = 0;
    for (int i = 0; i < 200; ++i) {
        const Vec3 p{s.eye.x + 60 + float(i*37 % 80 - 40), s.eye.y + 500 + float(i*53 % 60 - 30), s.eye.z - 160 + float(i*71 % 180)};
        const auto a = through(low, p), b = through(high, p);
        const auto lit = [&](float up) {  // a surface `up` units over the floor, in the same pixel
            const double e = height(s.shadow.plane, s.eye);
            const auto& l = s.shadow.light;
            const double t = height(s.shadow.plane, l)/(height(s.shadow.plane, l) - height(s.shadow.plane, p)), u = (e - up)/e;
            const Vec3 q{float(l.x + (p.x-l.x)*t), float(l.y + (p.y-l.y)*t), float(l.z + (p.z-l.z)*t)};
            const auto z = through(s.wvp, {float(s.eye.x + (q.x-s.eye.x)*u), float(s.eye.y + (q.y-s.eye.y)*u), float(s.eye.z + (q.z-s.eye.z)*u)});
            return a.z/a.w >= z.z/z.w && b.z/b.w <= z.z/z.w;
        };
        CHECK(lit(0));
        CHECK(lit(2.5f));
        CHECK(lit(-2.5f));
        CHECK(!lit(6));     // a box, a wall, a leg
        CHECK(!lit(40));
        CHECK(!lit(-6));    // over the edge of a roof
        CHECK(!lit(-3000));
        ++seen;
    }
    CHECK(seen == 200);
}

// The light list keeps the outline: the full mesh and the list, pressed flat from four sides on a grid of a hundredth
// of its size.
TEST(body_shadow_keeps_the_outline_with_a_thousand_triangles) {
    const char* data = std::getenv("ME_FLIGHT_STAGE");
    const std::filesystem::path dir = data ? std::filesystem::path(data)/"characters" : std::filesystem::path();
    if (!data || !std::filesystem::exists(dir)) { amrtest::skip("requires ME_FLIGHT_STAGE with characters"); return; }
    int meshes = 0;
    double worst = 1;
    size_t most = 0;
    for (const auto& file : std::filesystem::directory_iterator(dir)) {
        if (file.path().extension() != ".vsk") continue;
        AliceMesh mesh;
        std::string error;
        if (!load_alice_mesh(file.path().string(), &mesh, &error)) { std::printf("    %s: %s\n", file.path().filename().c_str(), error.c_str()); CHECK(false); continue; }
        if (mesh.bones.size() < 30 || mesh.indices.size() < 2400) continue;
        const auto full = shadow_triangles(mesh, mesh.indices.size()), few = shadow_triangles(mesh, 1000);
        CHECK(!few.empty() && few.size() <= 3000 && few.size() % 3 == 0);
        CHECK(*std::max_element(few.begin(), few.end()) < mesh.vertices.size());
        most = std::max(most, few.size()/3);
        for (const Vec3 from : {unit(1, 0, 1), unit(0, 1, 1), unit(-1, .5f, .7f), unit(.2f, .1f, 1)}) {
            constexpr int n = 240;
            const Vec3 lo = mesh.bounds_min, hi = mesh.bounds_max;
            const float unit_ = std::max({hi.x-lo.x, hi.y-lo.y, hi.z-lo.z})/100;
            const Vec3 mid{(lo.x+hi.x)/2, (lo.y+hi.y)/2, (lo.z+hi.z)/2};
            const auto print = [&](const std::vector<uint16_t>& list) {
                std::vector<uint8_t> grid(n*n);
                for (size_t i = 0; i < list.size(); i += 3) {
                    float x[3], y[3];
                    for (int k = 0; k < 3; ++k) {
                        const auto& p = mesh.vertices[list[i+k]].pos;
                        x[k] = (p.x-mid.x - from.x/from.z*(p.z-mid.z))/unit_ + n/2, y[k] = (p.y-mid.y - from.y/from.z*(p.z-mid.z))/unit_ + n/2;
                    }
                    const float area = (x[1]-x[0])*(y[2]-y[0]) - (x[2]-x[0])*(y[1]-y[0]);
                    if (std::abs(area) < 1e-6f) continue;
                    for (int v = std::max(0, int(*std::min_element(y, y+3))); v <= std::min(n-1, int(*std::max_element(y, y+3))); ++v)
                        for (int u = std::max(0, int(*std::min_element(x, x+3))); u <= std::min(n-1, int(*std::max_element(x, x+3))); ++u) {
                            const float px = u + .5f, py = v + .5f;
                            const float b = ((px-x[0])*(y[2]-y[0]) - (x[2]-x[0])*(py-y[0]))/area, c = ((x[1]-x[0])*(py-y[0]) - (px-x[0])*(y[1]-y[0]))/area;
                            if (b >= 0 && c >= 0 && b + c <= 1) grid[size_t(v)*n + u] = 1;
                        }
                }
                return grid;
            };
            const auto a = print(full), b = print(few);
            int both = 0, any = 0;
            for (size_t i = 0; i < a.size(); ++i) both += a[i] & b[i], any += a[i] | b[i];
            const double same = any ? double(both)/any : 0;
            if (same < .82) std::printf("    %s: %.3f of the outline\n", file.path().filename().c_str(), same);
            worst = std::min(worst, same);
        }
        ++meshes;
    }
    std::printf("    %d meshes, at most %zu triangles, at least %.3f of the outline\n", meshes, most, worst);
    CHECK(meshes > 0);
    CHECK(worst > .82);
}
