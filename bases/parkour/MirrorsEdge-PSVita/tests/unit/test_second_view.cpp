// The second view of a frame (vita/second_view.h): its matrix, what a mirror shows, and its list of triangles.
#include "test.h"
#include "vita/scene_lod_stream.h"
#include "vita/second_view.h"
#include "vita/picture_below.h"

#include <algorithm>
#include <array>
#include <random>
#include <set>

using namespace amr::vita;
namespace {

struct Seen { double x, y, z, w; };
Seen through(const float m[16], const float p[3]) {
    double out[4];
    for (int c = 0; c < 4; ++c) out[c] = double(p[0])*m[c] + double(p[1])*m[4+c] + double(p[2])*m[8+c] + m[12+c];
    return {out[0]/out[3], out[1]/out[3], out[2]/out[3], out[3]};
}

// A mirror that looks along -x at x = 600, and a camera in front of it that is turned, tilted and rolled.
const Plane kMirror{{-1, 0, 0}, -600};
Camera eye() {
    Camera c;
    c.x = 40, c.y = -30, c.z = 80, c.yaw = .2f, c.pitch = -.1f, c.roll = .15f, c.zfar = 50000;
    return c;
}

// 20 x 20 boxes in a level of 40 source draws with one material each two draws; every box has three levels.
struct Town {
    SceneLods lods;
    std::vector<SceneDraw> source;
    std::vector<float> centers;
    size_t indices = 0;
    Town(bool wide = false) {
        std::mt19937 dice(7);
        const auto random = [&](float lo, float hi) { return std::uniform_real_distribution<float>(lo, hi)(dice); };
        for (unsigned d = 0; d < 40; ++d) {
            SceneDraw draw;
            draw.material_index = int(d/2);
            draw.first_vertex = d*(wide ? 40000 : 200);
            draw.vertex_count = wide ? 40000 : 200;
            source.push_back(draw);
            centers.insert(centers.end(), {float(d), 0, 0});
            if (!(d & 1)) lods.groups.push_back(d), lods.exact_groups.push_back(0);
        }
        for (unsigned i = 0; i < 400; ++i) {
            SceneLodCluster c;
            c.draw = i/10;
            c.group = c.draw/2;
            const float at[3] = {random(-3000, 3000), random(-3000, 3000), random(-300, 300)};
            for (int k = 0; k < 3; ++k) c.bounds.lo[k] = at[k]-random(5, 60), c.bounds.hi[k] = at[k]+random(5, 60);
            for (unsigned l = 0; l < 3; ++l) {
                c.first[l] = unsigned(lods.relative.size());
                c.count[l] = 900-300*l;
                c.error[l] = float(l)*random(.1f, 3);
                for (unsigned j = 0; j < c.count[l]; ++j)
                    lods.relative.push_back(uint16_t((i%10)*(wide ? 3000 : 18) + j%17));
            }
            indices += c.count[0];
            lods.clusters.push_back(c);
        }
    }
};

using Triangles = std::multiset<std::vector<unsigned>>;
Triangles triangles(const std::vector<SceneDraw>& draws, const uint16_t* indices) {
    Triangles all;
    for (const auto& d : draws) for (unsigned j = 0; j < d.index_count; j += 3)
        all.insert({unsigned(d.material_index), d.first_vertex + indices[d.first_index+j], d.first_vertex + indices[d.first_index+j+1],
                    d.first_vertex + indices[d.first_index+j+2]});
    return all;
}

}  // namespace

TEST(second_view_mirror_keeps_its_own_points_in_place) {
    const auto camera = eye();
    const float aspect = 960.f/544;
    float straight[16];
    camera_view_projection(camera, aspect, straight);
    const auto view = mirrored_view(camera, aspect, 272, kMirror);
    CHECK_NEAR(view.eye[0], 1160.f, 1e-3f);
    CHECK_NEAR(view.eye[1], -30.f, 1e-4f);
    CHECK_NEAR(view.eye[2], 80.f, 1e-4f);
    CHECK(view.turned);
    for (float y = -300; y <= 300; y += 50) for (float z = -200; z <= 300; z += 50) {
        const float p[3] = {600, y, z};
        const auto a = through(straight, p), b = through(view.matrix, p);
        CHECK(std::fabs(a.x-b.x) < 1e-4 && std::fabs(a.y-b.y) < 1e-4);
        CHECK(std::fabs(b.z+1) < 1e-3);  // the near side of the picture
    }
}

TEST(second_view_mirror_shows_the_turned_world) {
    const auto camera = eye();
    float straight[16];
    camera_view_projection(camera, 1.5f, straight);
    const auto view = mirrored_view(camera, 1.5f, 272, kMirror);
    std::mt19937 dice(3);
    std::uniform_real_distribution<float> far(-9000, 9000);
    double before = -1;
    int in = 0;
    for (int i = 0; i < 4000; ++i) {
        const float p[3] = {far(dice), far(dice), far(dice)}, image[3] = {1200-p[0], p[1], p[2]};
        const auto a = through(straight, image), b = through(view.matrix, p);
        CHECK(std::fabs(a.w-b.w) < .02);
        if (a.w < 16 || std::fabs(a.x) > 1 || std::fabs(a.y) > 1) continue;
        CHECK(std::fabs(a.x-b.x) < 2e-3 && std::fabs(a.y-b.y) < 2e-3);
        // Behind the mirror nothing is seen, and what is in front of it stays in the depth range.
        CHECK((p[0] < 600) == (b.z > -1));
        if (p[0] >= 600) continue;
        CHECK(b.z < 1.0001);
        ++in;
    }
    CHECK(in > 100);
    // Along one ray of the eye the depth grows.
    for (float t = 1.1f; t < 40; t *= 1.3f) {
        const float at[3] = {view.eye[0]-560*t, view.eye[1]-40*t, view.eye[2]-20*t};
        const auto b = through(view.matrix, at);
        CHECK(b.z > before);
        before = b.z;
    }
}

TEST(second_view_eye_behind_the_mirror_keeps_the_usual_depth) {
    auto camera = eye();
    camera.x = 640;
    float straight[16], same[16];
    camera_view_projection(camera, 1.5f, straight);
    std::copy_n(straight, 16, same);
    const float at[3] = {camera.x, camera.y, camera.z};
    const Plane ahead{{1, 0, 0}, 600};
    CHECK(!clip_at(same, at, ahead));
    CHECK(std::equal(straight, straight+16, same));
}

TEST(second_view_list_is_what_a_main_view_would_draw) {
    for (const bool wide : {false, true}) {
        Town town(wide);
        SceneLodOptions options;
        options.enabled = options.index16 = true;
        options.cull_pixels = 4;
        options.cull_min_distance = 500;
        std::vector<uint16_t> main(town.indices), before, own(town.indices);
        SceneLodStream stream;
        CHECK(stream.reset(town.lods, town.source, &town.centers, options, main.data(), main.size()*2));
        Camera first = eye();
        stream.select(first, 960, 1.5f, 0);
        while (stream.pending()) stream.upload();
        before = main;
        const auto chosen = stream.selection();
        size_t most = 0;
        for (int turn = 0; turn < 24; ++turn) {
            Camera camera = eye();
            camera.yaw = float(turn)*.27f;
            camera.x += float(turn)*30;
            const auto view = second_view(camera, 480, 320);
            SecondList list;
            list.begin(own.data(), own.size());
            stream.look(view, 0, list);
            CHECK(list.used == list.wanted);
            // A fresh stream has no history: its first choice is the one that a view without history makes.
            std::vector<uint16_t> other(town.indices);
            SceneLodStream alone;
            CHECK(alone.reset(town.lods, town.source, &town.centers, options, other.data(), other.size()*2));
            alone.select(camera, 480, 1.5f, 0);
            while (alone.pending()) alone.upload();
            const auto ours = triangles(list.draws, own.data());
            CHECK(ours == triangles(alone.draws(), other.data()));
            CHECK(list.centers.size() == list.draws.size()*3);
            most = std::max(most, ours.size());
        }
        CHECK(most > 5000);
        CHECK(before == main && chosen == stream.selection());
    }
}

TEST(second_view_list_leaves_out_what_is_far_or_has_no_room) {
    Town town;
    SceneLodOptions options;
    options.enabled = options.index16 = true;
    std::vector<uint16_t> main(town.indices), own(town.indices);
    SceneLodStream stream;
    CHECK(stream.reset(town.lods, town.source, &town.centers, options, main.data(), main.size()*2));
    auto view = second_view(eye(), 32, 32);
    SecondList all, near, small;
    all.begin(own.data(), own.size());
    stream.look(view, 0, all);
    view.reach = 1000;
    near.begin(own.data(), own.size());
    stream.look(view, 0, near);
    CHECK(near.used && near.used < all.used);
    small.begin(own.data(), 1500);
    stream.look(view, 0, small);
    CHECK(small.used <= 1500 && small.used && small.wanted == near.wanted);
    // A list that has served other views gives what a new one gives, and takes no more memory.
    const std::vector<uint16_t> few(own.begin(), own.begin() + std::ptrdiff_t(small.used));
    const auto* memory = all.seen.data();
    const auto room = all.seen.capacity();
    all.begin(own.data(), 1500);
    stream.look(view, 0, all);
    CHECK(memory && all.seen.data() == memory && all.seen.capacity() == room);
    CHECK(all.used == small.used && all.wanted == small.wanted && all.draws.size() == small.draws.size() && all.centers == small.centers);
    CHECK(std::equal(few.begin(), few.end(), own.begin()));
    small.begin(own.data(), own.size());
    stream.look(PictureBelow::view(view.eye), 0, small);  // four lines, which do not use `gone`
    small.begin(own.data(), 1500);
    stream.look(view, 0, small);
    CHECK(all.used == small.used && std::equal(few.begin(), few.end(), own.begin()));
}

TEST(second_view_pace) {
    SecondPace pace;
    pace.seconds = 1;
    pace.moved = 245;
    const float a[3] = {0, 0, 0}, b[3] = {200, 0, 0}, c[3] = {200, 200, 0};
    CHECK(pace.due(5, a));
    pace.done(5, a);
    CHECK(!pace.due(5.5, c));
    CHECK(!pace.due(6.5, b));
    CHECK(pace.due(6.5, c));
}

// Points along the four lines, close together, say which boxes they go through. What one only grazes may go either way.
TEST(second_view_of_four_lines_has_what_they_meet) {
    Town town;
    SceneLodOptions options;
    options.enabled = options.index16 = true;
    options.cull_pixels = 0;
    std::vector<uint16_t> main(town.indices), own(town.indices);
    SceneLodStream stream;
    CHECK(stream.reset(town.lods, town.source, &town.centers, options, main.data(), main.size()*2));
    std::mt19937 dice(11);
    std::uniform_real_distribution<float> part(.02f, .98f);
    // Every fourth draw is drawn for two objects, up to 500 and up to 1500 from the middle of the town; draw 5 for one.
    DrawReaches::Level far;
    far.draws = 40;
    for (unsigned d = 0; d < 40; ++d) {
        if (d % 4 == 0) for (const float reach : {d % 8 ? 500.f : 1500.f, d % 8 ? 1500.f : 500.f}) far.rows.push_back({d, {0, 0, 0}, reach});
        if (d == 5) far.rows.push_back({d, {900, 0, 0}, 400});
    }
    CHECK(stream.set_reaches(far));
    const auto gone = [&](unsigned draw, const float* p) {
        const double here = std::hypot(std::hypot(p[0], p[1]), p[2]), other = std::hypot(std::hypot(p[0]-900, p[1]), p[2]);
        return draw % 4 == 0 ? here > 1500 : draw == 5 && other > 400;
    };
    size_t met = 0, wrong = 0, left_out = 0;
    for (unsigned turn = 0; turn < 100; ++turn) {
        // An eye from which one of the lines goes through the middle of a box.
        const auto& aim = town.lods.clusters[turn*4 + turn%4];
        const float slope = 2.835641f, line[4][3] = {{-slope, -slope, -1}, {slope, -slope, -1}, {-slope, slope, -1}, {slope, slope, -1}};
        const float t = part(dice)*1000;
        float at[3];
        for (int k = 0; k < 3; ++k) at[k] = (aim.bounds.lo[k] + aim.bounds.hi[k])/2 - line[turn/4%4][k]*t;
        {
            const auto view = PictureBelow::view(at);
            SecondList list;
            list.begin(own.data(), own.size());
            stream.look(view, 0, list);
            std::set<unsigned> got;  // a cluster is ten to a draw, 18 vertices each
            for (const auto& t : triangles(list.draws, own.data())) got.insert(t[1]/200*10 + t[1]%200/18);
            for (unsigned i = 0; i < 400; ++i) {
                const auto& b = town.lods.clusters[i].bounds;
                bool inside = false, close = false;
                for (int j = 0; j < 4*4000 && !inside; ++j) {
                    const float down = float(j/4)/4;
                    bool in = true, by = true;
                    for (int k = 0; k < 3; ++k) {
                        const float p = at[k] + line[j%4][k]*down;
                        in = in && p > b.lo[k] && p < b.hi[k];
                        by = by && p > b.lo[k]-1 && p < b.hi[k]+1;
                    }
                    inside = in, close = close || by;
                }
                const bool hidden = gone(i/10, at);
                met += inside, left_out += inside && hidden;
                wrong += (inside && !hidden && !got.count(i)) || ((!close || hidden) && got.count(i));
            }
        }
    }
    CHECK_EQ(wrong, size_t(0));
    CHECK(met >= 100 && left_out > 10);
}

TEST(second_view_box_that_moves) {
    const SceneBounds box{{-1, -2, -3}, {4, 5, 6}};
    // A quarter turn about z, then away: x to y, y to -x.
    const float turn[16] = {0, 1, 0, 0,  -1, 0, 0, 0,  0, 0, 1, 0,  100, 200, 300, 1};
    const auto out = moved_box(box, turn);
    const float lo[3] = {95, 199, 297}, hi[3] = {102, 204, 306};
    for (int k = 0; k < 3; ++k) { CHECK_NEAR(out.lo[k], lo[k], 1e-4f); CHECK_NEAR(out.hi[k], hi[k], 1e-4f); }
}

// The four lines of the PC, tan(80)/2 to each side for one down, go through the middle of the pixels that are read.
TEST(second_view_below_the_player_reads_four_lines) {
    const float eye[3] = {120, -340, 560};
    const auto v = PictureBelow::view(eye);
    CHECK_NEAR(v.lines, 2.835641f, 1e-4f);
    CHECK_NEAR(v.deep, 1000.f, 1e-3f);
    CHECK(v.movers && !v.blended);
    std::set<std::pair<int, int>> pixels;
    for (int i = 0; i < 4; ++i) {
        for (const float down : {50.f, 400.f, 990.f}) {
            const float side = v.lines*down;
            const float p[3] = {eye[0] + (i & 1 ? side : -side), eye[1] + (i & 2 ? side : -side), eye[2] - down};
            const auto seen = through(v.matrix, p);
            const double x = (seen.x+1)*16, y = (1-seen.y)*16;
            CHECK(std::fabs(x - std::floor(x) - .5) < 2e-3 && std::fabs(y - std::floor(y) - .5) < 2e-3);
            CHECK(seen.z > -1 && seen.z < 1);
            pixels.insert({int(x), int(y)});
        }
    }
    CHECK(pixels == (std::set<std::pair<int, int>>{{7, 7}, {7, 24}, {24, 7}, {24, 24}}));

    std::vector<uint8_t> image(32*32*4, 255);
    const auto put = [&](int x, int y, uint8_t r, uint8_t g, uint8_t b) {
        auto* p = &image[size_t(y*32 + x)*4];
        p[0] = r, p[1] = g, p[2] = b;
    };
    put(7, 7, 0, 20, 60), put(24, 7, 40, 20, 60), put(7, 24, 0, 20, 60), put(24, 24, 40, 20, 60);
    SmallPicture picture;
    picture.width = picture.height = 32, picture.exposure = 2;
    PictureBelow below;
    uint64_t asked = 0;
    bool busy = true;
    const auto ask = [&](const SecondView& from, uint64_t id) {
        CHECK(from.lines > 0);
        if (!busy) asked = id;
        return !busy;
    };
    float c[3];
    below.tick(10, eye, picture, ask);
    CHECK(!below.waits && !asked);
    busy = false;
    below.tick(10.1, eye, picture, ask);
    CHECK_EQ(asked, uint64_t(1));
    below.colour(10.1, c);
    for (float x : c) CHECK_NEAR(x, .215861f, 1e-6f);
    // Not the picture that it asked for, then the right one: the first is there at once.
    picture.pixels = image.data(), picture.id = 7;
    below.tick(10.2, eye, picture, ask);
    CHECK(below.waits);
    picture.id = 1;
    below.tick(10.3, eye, picture, ask);
    below.colour(10.3, c);
    // Up to 64 of 255 the curve of the picture is a straight line, 255/1023.
    CHECK_NEAR(c[0], 20/1023.f/2, 1e-6f);
    CHECK_NEAR(c[1], 20/1023.f/2, 1e-6f);
    CHECK_NEAR(c[2], 60/1023.f/2, 1e-6f);
    // She stands: nothing new. She has gone 245 units: a new one, but not in the same second.
    const float there[3] = {eye[0] + 245, eye[1], eye[2]};
    below.tick(11, there, picture, ask);
    CHECK_EQ(asked, uint64_t(1));
    below.tick(12, eye, picture, ask);
    CHECK_EQ(asked, uint64_t(1));
    below.tick(12, there, picture, ask);
    CHECK_EQ(asked, uint64_t(2));
    for (int y : {7, 24}) for (int x : {7, 24}) put(x, y, 60, 60, 60);
    picture.id = 2;
    below.tick(12.2, there, picture, ask);
    for (const auto& [now, share] : {std::pair<double, float>{12.2, 0.f}, {12.45, .5f}, {12.7, 1.f}, {20, 1.f}}) {
        below.colour(now, c);
        CHECK_NEAR(c[0], (20 + 40*share)/1023.f/2, 1e-6f);
        CHECK_NEAR(c[2], 60/1023.f/2, 1e-6f);
    }
    // A picture without an exposure is grey, not endless.
    for (const float none : {0.f, -1.f, NAN}) {
        picture.exposure = none;
        PictureBelow::read(picture, c);
        for (float x : c) CHECK_NEAR(x, .215861f, 1e-6f);
    }
    // The clock goes back with a game that is loaded.
    below.tick(3, there, picture, ask);
    CHECK_EQ(asked, uint64_t(3));
}

TEST(second_view_half_rate_keeps_first_and_authored_limit) {
    const float eye[3]{};
    for (bool half : {false, true}) {
        SecondPace pace;
        int draws = 0;
        for (int i = 0; i < 60; ++i) {
            const double now = i / 30.;
            if (pace.mirror_due(now, eye, half)) {
                ++draws;
                pace.done(now, eye);
            }
        }
        CHECK_EQ(draws, half ? 30 : 60);
        pace = {};
        pace.seconds = .2;
        CHECK(pace.mirror_due(0, eye, half));
        pace.done(0, eye);
        CHECK(!pace.mirror_due(.1, eye, half));
        CHECK(pace.mirror_due(.2, eye, half));
    }
}

TEST(second_view_mirror_overlay_reuses_main_order_only_for_this_frame) {
    MirrorSurfaces mirror;
    mirror.begin(7);
    for (int bucket : {0, 1})
        for (int i = 0; i < 5000; ++i)
            mirror.visit(i == 12 ? 7 : 3, uint32_t(i + bucket * 5000), bucket ? 42 : -1);
    CHECK_EQ(mirror.rows.size(), 2u);
    CHECK_EQ(mirror.rows.at(0).index, 12u);
    CHECK_EQ(mirror.rows.at(0).mover, -1);
    CHECK_EQ(mirror.rows.at(1).index, 5012u);
    CHECK_EQ(mirror.rows.at(1).mover, 42);
    mirror.begin(3);
    mirror.visit(7, 12, 0);
    CHECK(mirror.rows.empty());
    mirror.begin(-1);
    mirror.visit(-1, 0, -1);
    CHECK(mirror.rows.empty());
}
