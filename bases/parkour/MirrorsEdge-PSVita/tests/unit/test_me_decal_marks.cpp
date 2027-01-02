// The marks of bullets: where one lies, which faces it takes and where its picture ends.
#include <cmath>
#include <vector>

#include "core/collision.h"
#include "core/me_decal_marks.h"
#include "test.h"
#include "vita/me_mark_draw.h"

using namespace amr;

namespace {
float along(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 from(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 across(const Vec3& a, const Vec3& b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float area(const std::vector<DecalCorner>& c) {
    float sum = 0;
    for (size_t i = 0; i + 2 < c.size(); i += 3) {
        const Vec3 n = across(from(c[i + 1].at, c[i].at), from(c[i + 2].at, c[i].at));
        sum += .5f * std::sqrt(along(n, n));
    }
    return sum;
}
// A shot into a wall that looks to +x.
DecalFrame wall(float degrees, float width = 20, float height = 10) { return me_decal_frame({5, 0, 100}, {0, 32768, 0}, degrees, width, height, -8, 8); }
}  // namespace

TEST(me_decal_marks_frame) {
    for (const float degrees : {0.f, 30.f, 90.f, 200.f, 359.f}) {
        const auto f = wall(degrees);
        CHECK_NEAR(f.normal.x, 1.f, 1e-5f);
        CHECK_NEAR(along(f.tangent, f.tangent), 1.f, 1e-5f);
        CHECK_NEAR(along(f.binormal, f.binormal), 1.f, 1e-5f);
        CHECK_NEAR(along(f.tangent, f.normal), 0.f, 1e-5f);
        CHECK_NEAR(along(f.binormal, f.normal), 0.f, 1e-5f);
        CHECK_NEAR(along(f.tangent, f.binormal), 0.f, 1e-5f);
        // The turn is that of DecalRotation.
        CHECK_NEAR(along(f.tangent, wall(0).tangent), std::cos(degrees * 3.14159265f / 180.f), 1e-5f);
    }
}

TEST(me_decal_marks_cut) {
    const Vec3 a[3] = {{5, -50, 50}, {5, 50, 50}, {5, 50, 150}}, b[3] = {{5, -50, 50}, {5, 50, 150}, {5, -50, 150}};
    for (const float degrees : {0.f, 33.f, 90.f, 250.f}) {
        const auto f = wall(degrees);
        std::vector<DecalCorner> out;
        me_decal_cut(f, a, out);
        me_decal_cut(f, b, out);
        CHECK_NEAR(area(out), 200.f, .01f);
        for (const auto& c : out) {
            CHECK(c.u > -1e-4f && c.u < 1.0001f && c.v > -1e-4f && c.v < 1.0001f);
            const Vec3 d = from(c.at, f.location);
            CHECK_NEAR(c.at.x, 5.f, 1e-4f);
            CHECK_NEAR(c.u, .5f - along(d, f.tangent) / 20, 1e-4f);
            CHECK_NEAR(c.v, .5f - along(d, f.binormal) / 10, 1e-4f);
        }
    }
    // A wall that ends inside the mark cuts the mark there.
    const Vec3 half[2][3] = {{{5, 0, 50}, {5, 50, 50}, {5, 50, 150}}, {{5, 0, 50}, {5, 50, 150}, {5, 0, 150}}};
    std::vector<DecalCorner> out;
    for (const auto& t : half) me_decal_cut(wall(0), t, out);
    CHECK_NEAR(area(out), 100.f, .01f);
}

TEST(me_decal_marks_faces) {
    const auto f = wall(0);
    CHECK(me_decal_faces(f, {1, 0, 0}, .001f, false));
    CHECK(!me_decal_faces(f, {-1, 0, 0}, .001f, false));
    CHECK(me_decal_faces(f, {-1, 0, 0}, .001f, true));
    CHECK(!me_decal_faces(f, {0, 1, 0}, .001f, true));
    const auto at = [&](float x, float y) {
        const Vec3 t[3] = {{x, y, 90}, {x, y + 20, 90}, {x, y + 10, 110}};
        return me_decal_meets(f, t);
    };
    CHECK(at(5, -10));
    CHECK(at(12, -10) && at(-2, -10));    // less than FarPlane away
    CHECK(!at(14, -10) && !at(-4, -10));  // another wall behind or before it
    CHECK(!at(5, 30) && !at(5, -60));     // beside it
}

TEST(me_decal_marks_take_one_component) {
    CollisionGeometry g;
    Object owner, wall_part, other_part;
    const auto quad = [&](float x, bool back, Object* part) {
        const Vec3 p[4] = {{x, -50, 50}, {x, 50, 50}, {x, 50, 150}, {x, -50, 150}};
        g.add_triangle(p[0], back ? p[2] : p[1], back ? p[1] : p[2], &owner, part);
        g.add_triangle(p[0], back ? p[3] : p[2], back ? p[2] : p[3], &owner, part);
    };
    quad(5, false, &wall_part);
    quad(3, true, &wall_part);  // the other side of a thin wall
    quad(6, false, &other_part);
    g.finalize();
    const auto f = wall(0);
    int seen = 0, front = 0;
    CHECK(g.mesh_faces(&wall_part, {-5, -20, 80}, {15, 20, 120}, [&](const Vec3 (&corner)[3], const Vec3& normal) {
        ++seen;
        CHECK(corner[0].x < 5.5f);
        front += me_decal_faces(f, normal, .001f, false);
    }));
    CHECK_EQ(seen, 4);
    CHECK_EQ(front, 2);
    CHECK(!g.mesh_faces(&owner, {-5, -20, 80}, {15, 20, 120}, [](const Vec3 (&)[3], const Vec3&) {}));
    int far = 0;
    g.mesh_faces(&wall_part, {-5, -20, 200}, {15, 20, 220}, [&](const Vec3 (&)[3], const Vec3&) { ++far; });
    CHECK_EQ(far, 0);
}

// Fresnel of the PC on glass: nothing straight before it, all of it along the pane, the same from both sides.
TEST(me_decal_marks_shine_goes_with_the_eye) {
    vita::MarkShine one;
    one.normal[2] = 1, one.power = .5f;
    const auto seen = [&](float x, float z) { const float eye[3] = {x, 0, z}; return one.strength(eye); };
    CHECK_EQ(seen(0, 100), 0.f);
    CHECK_EQ(seen(100, 0), 1.f);
    CHECK(std::fabs(seen(100, 100) - std::sqrt(1 - std::sqrt(.5f))) < 1e-5f);
    CHECK_EQ(seen(100, 100), seen(100, -100));
    one.power = 0;
    CHECK_EQ(seen(0, 100), 1.f);
}

#include "core/world.h"
namespace amr {
struct DecalMarksTest {
    static void add(DecalMarks& set, Object* component, Object* receiver, unsigned order) {
        DecalMark mark;
        mark.component = component;
        mark.receiver = receiver;
        mark.order = order;
        mark.picture = 0;
        mark.corners.resize(33);
        set.insert(std::move(mark));
    }
    static bool has(const DecalMarks& set, Object* component) { return set.lies(component); }
};
}

TEST(me_decal_marks_probe_clusters_swaps_and_overflow) {
    Linker linker;
    Vm vm(linker);
    World world(linker, vm);
    DecalMarks set(world);
    std::vector<Object> objects(402);
    for (unsigned i = 0; i < 400; ++i)
        DecalMarksTest::add(set, &objects[i], &objects[400 + i % 2], i);
    for (unsigned i = 0; i < 400; i += 5) set.detached(&objects[i]);
    set.detached(&objects[400]);
    for (unsigned i = 0; i < 400; ++i)
        CHECK_EQ(DecalMarksTest::has(set, &objects[i]), bool(i % 2 && i % 5));
    unsigned expected = 399, count = 0, corners = 0;
    for (auto* mark = set.newest(); mark; mark = set.older(*mark)) {
        while (!(expected % 2 && expected % 5)) --expected;
        CHECK_EQ(mark->order, expected--);
        if (corners + mark->corners.size() <= 4096) corners += unsigned(mark->corners.size());
        ++count;
    }
    CHECK_EQ(count, 160u);
    CHECK_EQ(corners, 4092u);
    set.detached(&objects[401]);
    CHECK(!set.newest());
    CHECK(set.marks().empty());
}
