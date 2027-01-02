// Property-based fuzz of pawn movement against docs/MOVEMENT.md.
//
// Each scene is built on a 1/64 uu grid in a local frame, so a copy translated
// by a grid-aligned origin up to 150k uu has exactly the same float geometry.
// Every scene runs at four origins in ALC1 and ALC3 and is checked against
// six invariants. Seeds are fixed, so a failure names a scene that reruns.
//
//   AMR_FUZZ_SCENES=n   scenes per kind (default 150)
//   AMR_FUZZ_SEED=n     base seed (default 20261201)
//   AMR_FUZZ_ONLY=kind:index   run one scene and print its ticks
//   AMR_FUZZ_PRINT=n    failures to print (default 40)
//   AMR_FUZZ_STRICT_TRANSLATION=1   fail on exact-start trajectory differences
#include <cinttypes>
#include <cstdlib>
#include <functional>

#include "player_fixture.h"

namespace {

constexpr double kGrid = 1.0 / 64.0;
const double kHalfWidth = double(kDefaultCollisionRadius * 0.70710678f);
constexpr double kHalfHeight = kDefaultCollisionHalfHeight;
constexpr double kStepHeight = kDefaultMaxStepHeight;
constexpr double kPi = 3.14159265358979323846;
constexpr double kReach = 2400;  // half size of floors and walls, uu

// Stated tolerances (docs/MOVEMENT.md, "Fuzz invariants").
constexpr double kPenetrationTol = 0.125;  // uu a box may overlap a closed solid
constexpr double kRestTol = 0.125;         // uu between a walking box and its ground
// Translated copies may differ by half a unit plus two float steps of the
// farthest origin (1/32 uu) per tick. Every tick rounds the position once,
// and a contact that falls one tick later costs that tick's acceleration.
constexpr double kTranslationTol = 0.5;
constexpr double kTranslationPerTick = 2 * kGrid;
constexpr double kProgressShare = 0.5;     // of the ideal slide step, per tick
constexpr double kBackwardTol = 0.05;      // uu a free slide may lose in one tick

struct D3 {
    double x = 0, y = 0, z = 0;
};
D3 operator+(D3 a, D3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
D3 operator-(D3 a, D3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
D3 operator*(D3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
double ddot(D3 a, D3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
D3 dcross(D3 a, D3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
double dlen(D3 a) { return std::sqrt(ddot(a, a)); }
D3 dunit(D3 a) {
    const double l = dlen(a);
    return l > 0 ? a * (1.0 / l) : a;
}
double quantize(double v) { return std::round(v / kGrid) * kGrid; }
D3 quantize(D3 v) { return {quantize(v.x), quantize(v.y), quantize(v.z)}; }
double box_support(D3 n) {
    return kHalfWidth * (std::fabs(n.x) + std::fabs(n.y)) + kHalfHeight * std::fabs(n.z);
}

struct Rng {
    uint64_t state;
    uint64_t next() {
        uint64_t z = (state += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    double uniform() { return double(next() >> 11) * (1.0 / 9007199254740992.0); }
    double uniform(double lo, double hi) { return lo + (hi - lo) * uniform(); }
    int pick(int n) { return int(next() % uint64_t(n)); }
    bool chance(double p) { return uniform() < p; }
    double sign() { return chance(0.5) ? 1.0 : -1.0; }
};

struct Tri {
    D3 v[3];
};

// A closed solid the box must stay out of. A half-space has no vertices and
// keeps the box on the side its normal points to. A polytope is convex and is
// tested with the separating axes of its faces, the box and their edge pairs.
struct Solid {
    D3 normal;
    double offset = 0;
    std::vector<D3> verts;
    std::vector<D3> axes;
    const char* name = "";
    bool starts_inside = false;
};

// Walkable ground the box may rest on: a convex polygon in XY under a plane.
struct Patch {
    std::vector<D3> poly;
    D3 normal;
    double offset = 0;
    bool reachable = true;
    double height(double x, double y) const { return (offset - normal.x * x - normal.y * y) / normal.z; }
};

// A direction that stays free while the condition holds. The pawn must gain
// `bound` uu along it on every walking tick.
struct Segment {
    D3 dir;
    double bound = 0;
    double to = 1e30;        // stop checking once dot(p, dir) passes this
    int clear_of = -1;       // active only while this solid is farther than 8 uu
    int touching = -1;       // active only while this solid is within 0.5 uu
};

struct Scene {
    std::string kind, desc;
    std::vector<Tri> tris;
    std::vector<Solid> solids;
    std::vector<Patch> ground;
    D3 start;
    bool place = true;
    int z_grid = 0;          // start height offset in grid steps
    int z_ulp = 0;           // start height offset in float steps
    uint8_t physics = PHYS_Walking;
    D3 velocity;
    D3 accel_dir;
    double accel = 2048;
    double dt = 1.0 / 30.0;
    int ticks = 45;
    bool must_land = false;
    std::vector<Segment> segments;
};

// Builds a scene in a canonical frame and stores it turned by a yaw.
struct Builder {
    Rng& rng;
    Scene scene;
    double cy = 1, sy = 0;
    explicit Builder(Rng& r, const char* kind) : rng(r) {
        scene.kind = kind;
        if (rng.chance(0.4)) {
            const int quarter = rng.pick(4);
            cy = quarter == 0 ? 1 : quarter == 2 ? -1 : 0;
            sy = quarter == 1 ? 1 : quarter == 3 ? -1 : 0;
        } else {
            const double yaw = rng.uniform(0, 2 * kPi);
            cy = std::cos(yaw);
            sy = std::sin(yaw);
        }
        scene.dt = rng.chance(0.6) ? 1.0 / 30.0 : rng.chance(0.5) ? 1.0 / 60.0 : 1.0 / 20.0;
        const int z = rng.pick(10);
        scene.z_grid = z == 0 ? -1 : z == 1 ? 1 : z == 2 ? -2 : 0;
        const int u = rng.pick(8);
        scene.z_ulp = u == 0 ? -1 : u == 1 ? 1 : 0;
    }
    D3 turn(D3 p) const { return {p.x * cy - p.y * sy, p.x * sy + p.y * cy, p.z}; }
    void tri(D3 a, D3 b, D3 c, D3 facing) {
        Tri t{{quantize(turn(a)), quantize(turn(b)), quantize(turn(c))}};
        if (ddot(dcross(t.v[1] - t.v[0], t.v[2] - t.v[0]), turn(facing)) < 0) std::swap(t.v[1], t.v[2]);
        scene.tris.push_back(t);
    }
    // A planar quad as two triangles on either diagonal, or as four around an
    // interior point that the grid (and `noise` grid steps) lifts off the plane.
    void quad(D3 p0, D3 p1, D3 p2, D3 p3, D3 facing, int noise = 0) {
        const int mode = rng.pick(3);
        if (mode == 0) {
            tri(p0, p1, p2, facing);
            tri(p0, p2, p3, facing);
        } else if (mode == 1) {
            tri(p0, p1, p3, facing);
            tri(p1, p2, p3, facing);
        } else {
            const double u = rng.uniform(0.2, 0.8), v = rng.uniform(0.2, 0.8);
            const D3 centre = (p0 * (1 - u) + p1 * u) * (1 - v) + (p3 * (1 - u) + p2 * u) * v +
                              dunit(facing) * (noise * kGrid);
            tri(p0, p1, centre, facing);
            tri(p1, p2, centre, facing);
            tri(p2, p3, centre, facing);
            tri(p3, p0, centre, facing);
        }
    }
    int half_space(D3 normal, D3 point, const char* name) {
        Solid s;
        s.normal = turn(dunit(normal));
        s.offset = ddot(s.normal, turn(point));
        s.name = name;
        scene.solids.push_back(s);
        return int(scene.solids.size()) - 1;
    }
    // An axis-aligned box in the canonical frame, with its six faces.
    int box(D3 lo, D3 hi, const char* name, bool faces = true) {
        Solid s;
        s.name = name;
        for (int i = 0; i < 8; ++i)
            s.verts.push_back(turn({i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z}));
        s.axes = {turn({1, 0, 0}), turn({0, 1, 0}), {0, 0, 1}, {1, 0, 0}, {0, 1, 0}};
        scene.solids.push_back(s);
        if (faces) {
            quad({lo.x, lo.y, hi.z}, {hi.x, lo.y, hi.z}, {hi.x, hi.y, hi.z}, {lo.x, hi.y, hi.z}, {0, 0, 1});
            quad({lo.x, lo.y, lo.z}, {hi.x, lo.y, lo.z}, {hi.x, hi.y, lo.z}, {lo.x, hi.y, lo.z}, {0, 0, -1});
            quad({lo.x, lo.y, lo.z}, {lo.x, hi.y, lo.z}, {lo.x, hi.y, hi.z}, {lo.x, lo.y, hi.z}, {-1, 0, 0});
            quad({hi.x, lo.y, lo.z}, {hi.x, hi.y, lo.z}, {hi.x, hi.y, hi.z}, {hi.x, lo.y, hi.z}, {1, 0, 0});
            quad({lo.x, lo.y, lo.z}, {hi.x, lo.y, lo.z}, {hi.x, lo.y, hi.z}, {lo.x, lo.y, hi.z}, {0, -1, 0});
            quad({lo.x, hi.y, lo.z}, {hi.x, hi.y, lo.z}, {hi.x, hi.y, hi.z}, {lo.x, hi.y, hi.z}, {0, 1, 0});
        }
        return int(scene.solids.size()) - 1;
    }
    // Ground under the plane through `point` with `normal`, over a canonical
    // rectangle in XY.
    void ground(double x0, double x1, double y0, double y1, D3 normal, D3 point, bool reachable = true) {
        Patch p;
        p.poly = {turn({x0, y0, 0}), turn({x1, y0, 0}), turn({x1, y1, 0}), turn({x0, y1, 0})};
        p.normal = turn(dunit(normal));
        p.offset = ddot(p.normal, turn(point));
        p.reachable = reachable;
        scene.ground.push_back(p);
    }
    // A sloped plane z = slope * x over the whole scene, as ground and solid.
    void ramp(double slope) {
        const double r = kReach;
        quad({-r, -r, -r * slope}, {r, -r, r * slope}, {r, r, r * slope}, {-r, r, -r * slope}, {-slope, 0, 1});
        half_space({-slope, 0, 1}, {0, 0, 0}, "ramp");
        ground(-r, r, -r, r, {-slope, 0, 1}, {0, 0, 0});
    }
    void floor(double x0 = -kReach, double x1 = kReach) {
        quad({x0, -kReach, 0}, {x1, -kReach, 0}, {x1, kReach, 0}, {x0, kReach, 0}, {0, 0, 1});
        half_space({0, 0, 1}, {0, 0, 0}, "floor");
        ground(x0, x1, -kReach, kReach, {0, 0, 1}, {0, 0, 0});
    }
    // A vertical wall whose face passes through `point` and looks along
    // `normal`, as a thin quad or as the near face of a thick slab.
    int wall(D3 normal, D3 point, const char* name, double z0 = -20, double z1 = 260) {
        const D3 n = dunit(normal), along{-n.y, n.x, 0};
        const double depth = rng.chance(0.5) ? 0 : rng.uniform(10, 80);
        const D3 a = point - along * kReach, b = point + along * kReach;
        quad({a.x, a.y, z0}, {b.x, b.y, z0}, {b.x, b.y, z1}, {a.x, a.y, z1}, n);
        if (depth > 0) {
            const D3 back = n * -depth;
            quad({a.x + back.x, a.y + back.y, z0}, {b.x + back.x, b.y + back.y, z0},
                 {b.x + back.x, b.y + back.y, z1}, {a.x + back.x, a.y + back.y, z1}, n * -1.0);
        }
        return half_space(n, point, name);
    }
    // Support of the turned box along a canonical direction.
    double support(D3 normal) const { return box_support(turn(dunit(normal))); }
    double gap() {
        const int g = rng.pick(8);
        return g == 0 ? 0 : g == 1 ? kGrid : g == 2 ? -kGrid : g == 3 ? -2 * kGrid : g == 4 ? 0.5
                                                                                  : rng.uniform(0, 60);
    }
    void start(D3 p, double lift = 0) {
        scene.start = quantize(turn(p + D3{0, 0, lift}));
    }
    void accel(D3 dir) { scene.accel_dir = turn(dunit(dir)); }
    void segment(D3 dir, double share, double to = 2000, int clear_of = -1, int touching = -1) {
        Segment s;
        s.dir = turn(dunit(dir));
        s.bound = kProgressShare * scene.accel * scene.dt * scene.dt * share;
        s.to = to;
        s.clear_of = clear_of;
        s.touching = touching;
        scene.segments.push_back(s);
    }
    double incidence() {
        if (rng.chance(0.25)) return rng.sign() * (kPi / 2 - std::pow(10.0, rng.uniform(-4, -2)));
        return rng.uniform(-89, 89) * kPi / 180;
    }
    double slope() { return std::tan(std::exp(rng.uniform(std::log(0.08), std::log(45.0))) * kPi / 180); }
};

char g_text[512];
template <typename... A>
std::string text(const char* format, A... a) {
    std::snprintf(g_text, sizeof g_text, format, a...);
    return g_text;
}

Scene floor_wall(Rng& rng) {
    Builder b(rng, "floor_wall");
    b.floor();
    const double xw = rng.uniform(40, 120);
    b.wall({-1, 0, 0}, {xw, 0, 0}, "wall");
    const double gap = b.gap(), phi = b.incidence();
    b.start({xw - b.support({1, 0, 0}) - gap, 0, kHalfHeight});
    b.scene.place = false;
    b.accel({std::cos(phi), std::sin(phi), 0});
    if (std::fabs(std::sin(phi)) >= 0.03)
        b.segment({0, std::sin(phi) > 0 ? 1.0 : -1.0, 0}, std::fabs(std::sin(phi)));
    b.scene.desc = text("gap %.4f incidence %.5f deg", gap, phi * 180 / kPi);
    return b.scene;
}

// A thin wall met at a grazing angle from a tiny distance, for many ticks.
Scene thin_graze(Rng& rng) {
    Builder b(rng, "thin_graze");
    b.floor();
    const double xw = rng.uniform(40, 120);
    if (rng.chance(0.5)) {
        b.tri({xw, -6000, -20}, {xw, 6000, -20}, {xw, 0, 2400}, {-1, 0, 0});
    } else {
        b.quad({xw, -kReach, -20}, {xw, kReach, -20}, {xw, kReach, 260}, {xw, -kReach, 260}, {-1, 0, 0});
    }
    b.half_space({-1, 0, 0}, {xw, 0, 0}, "thin wall");
    const double gap = rng.chance(0.5) ? rng.pick(4) * kGrid : rng.uniform(0, 0.05);
    const double graze = std::pow(10.0, rng.uniform(-4.5, -1.5)), side = rng.sign();
    b.start({xw - b.support({1, 0, 0}) - gap, -side * 300, kHalfHeight});
    b.scene.place = false;
    b.scene.ticks = 90;
    b.accel({std::sin(graze), side * std::cos(graze), 0});
    b.segment({0, side, 0}, std::cos(graze));
    b.scene.desc = text("gap %.4f graze %.6f rad", gap, graze);
    return b.scene;
}

// A spawn inside a sheet, driven into it by less than the ride slack per tick.
Scene deep_graze(Rng& rng) {
    Builder b(rng, "deep_graze");
    b.floor();
    const double x = quantize(rng.uniform(40, 120));
    b.tri({x, -6000, -20}, {x, 6000, -20}, {x, 0, 2400}, {-1, 0, 0});
    const int wall = b.half_space({-1, 0, 0}, {x, 0, 0}, "overlapping sheet");
    b.scene.solids[wall].starts_inside = true;
    const double depth = rng.uniform(0.15, 0.75);
    const double graze = rng.uniform(0.00008, 0.00019), side = rng.sign();
    b.start({x - b.support({1, 0, 0}) + depth, -side * 300, kHalfHeight});
    b.scene.place = false;
    b.scene.ticks = 90;
    b.accel({graze, side, 0});
    b.segment({0, side, 0}, 1.0);
    b.scene.desc = text("depth %.4f graze %.7f rad", depth, graze);
    return b.scene;
}

Scene ramp_wall(Rng& rng) {
    Builder b(rng, "ramp_wall");
    const double slope = b.slope();
    b.ramp(slope);
    const double xw = rng.uniform(40, 200);
    b.wall({-1, 0, 0}, {xw, 0, 0}, "wall", -600, 700);
    const double gap = b.gap(), phi = rng.chance(0.15) ? 0 : rng.uniform(-80, 80) * kPi / 180;
    const double x = xw - b.support({1, 0, 0}) - gap;
    b.start({x, 0, slope * x + kHalfHeight}, 40);
    b.accel({std::cos(phi), std::sin(phi), 0});
    if (std::fabs(std::sin(phi)) >= 0.05)
        b.segment({0, std::sin(phi) > 0 ? 1.0 : -1.0, 0}, std::fabs(std::sin(phi)));
    b.scene.desc = text("slope %.3f deg gap %.4f incidence %.3f deg", std::atan(slope) * 180 / kPi, gap,
                        phi * 180 / kPi);
    return b.scene;
}

// A ramp between two side walls. The pawn pushes into one wall and must keep
// walking along the corridor, uphill or downhill.
Scene corridor(Rng& rng) {
    Builder b(rng, "corridor");
    const double slope = b.slope() * (rng.chance(0.75) ? 1 : -1);
    b.ramp(slope);
    const double support = b.support({0, 1, 0});
    const double half = support + rng.uniform(2, 150);
    b.wall({0, -1, 0}, {0, half, 0}, "left wall", -kReach - 200, kReach + 200);
    b.wall({0, 1, 0}, {0, -half, 0}, "right wall", -kReach - 200, kReach + 200);
    const double gap = std::min(b.gap(), 2 * (half - support) - 0.5);
    const double phi = rng.chance(0.2) ? std::pow(10.0, rng.uniform(-4, -2))
                                       : rng.uniform(3, 87) * kPi / 180;
    const double y = half - support - gap;
    b.start({-300, y, -300 * slope + kHalfHeight}, 40);
    b.scene.ticks = 60;
    b.accel({std::cos(phi), std::sin(phi), 0});
    const double cos2 = slope > 0 ? 1 / (1 + slope * slope) : 1;
    b.segment({1, 0, 0}, std::cos(phi) * cos2);
    b.scene.desc = text("slope %.3f deg half width %.3f gap %.4f incidence %.5f deg",
                        std::atan(slope) * 180 / kPi, half, gap, phi * 180 / kPi);
    return b.scene;
}

// Two walls meeting in a concave corner on a flat floor. The pawn slides
// along the first into the second and leaves along it when the push allows.
Scene corner(Rng& rng) {
    Builder b(rng, "corner");
    b.floor();
    const double alpha = rng.uniform(45, 170) * kPi / 180;
    const D3 tb{std::cos(alpha), std::sin(alpha), 0}, nb{std::sin(alpha), -std::cos(alpha), 0};
    const int wall_a = b.wall({0, 1, 0}, {0, 0, 0}, "wall A");
    const int wall_b = b.wall(nb, {0, 0, 0}, "wall B");
    (void)wall_a;
    const double gap = b.gap(), phi = rng.uniform(0, 60) * kPi / 180;
    const double y = b.support({0, 1, 0}) + gap;
    // Far enough along A that the box starts 30 to 180 uu clear of B.
    const double x = (b.support(nb) + rng.uniform(30, 180) + nb.y * -y) / nb.x;
    b.start({x, y, kHalfHeight});
    b.scene.place = false;
    b.scene.ticks = 70;
    const D3 push{-std::cos(phi), -std::sin(phi), 0};
    b.accel(push);
    b.segment({-1, 0, 0}, std::cos(phi), 1e30, wall_b);
    if (ddot(push, tb) >= 0.1) b.segment(tb, ddot(push, tb), 500, -1, wall_b);
    b.scene.desc = text("corner %.2f deg gap %.4f push %.2f deg", alpha * 180 / kPi, gap, phi * 180 / kPi);
    return b.scene;
}

// The end of a wall: the pawn slides along a box face and past its corner.
Scene wall_end(Rng& rng) {
    Builder b(rng, "wall_end");
    b.floor();
    b.box({0, -200, -20}, {400, 0, 260}, "wall block");
    const double gap = b.gap(), phi = rng.uniform(2, 70) * kPi / 180;
    b.start({rng.uniform(60, 200), b.support({0, 1, 0}) + gap, kHalfHeight});
    b.scene.place = false;
    b.scene.ticks = 60;
    b.accel({-std::cos(phi), -std::sin(phi), 0});
    b.segment({-1, 0, 0}, std::cos(phi), 1500);
    b.scene.desc = text("gap %.4f push %.2f deg", gap, phi * 180 / kPi);
    return b.scene;
}

// A flat wall that leans away from or over the pawn, split into triangles
// whose normals differ by the vertex grid.
Scene sloped_quad(Rng& rng) {
    Builder b(rng, "sloped_quad");
    b.floor();
    const double nz = rng.sign() * rng.uniform(0.35, 0.65), nx = -std::sqrt(1 - nz * nz);
    const D3 n{nx, 0, nz}, up{nz, 0, -nx};
    const double xw = rng.uniform(60, 140);
    const D3 foot{xw, 0, 0};
    const D3 lo = foot - up * 40, hi = foot + up * 400;
    b.quad({lo.x, -kReach, lo.z}, {lo.x, kReach, lo.z}, {hi.x, kReach, hi.z}, {hi.x, -kReach, hi.z}, n,
           rng.pick(3) - 1);
    b.half_space(n, foot, "sloped wall");
    const double gap = b.gap(), phi = b.incidence();
    const double x = xw + (gap + b.support(n) - nz * kHalfHeight) / nx;
    b.start({x, 0, kHalfHeight});
    b.scene.place = false;
    b.scene.ticks = 60;
    b.accel({std::cos(phi), std::sin(phi), 0});
    if (std::fabs(std::sin(phi)) >= 0.05)
        b.segment({0, std::sin(phi) > 0 ? 1.0 : -1.0, 0}, std::fabs(std::sin(phi)));
    b.scene.desc = text("normal z %.4f gap %.4f incidence %.5f deg", nz, gap, phi * 180 / kPi);
    return b.scene;
}

// A step or a flight of stairs. Up to MaxStepHeight the pawn climbs it. A
// taller one is a wall and its top is out of reach.
Scene step(Rng& rng) {
    Builder b(rng, "step");
    const double xs = rng.uniform(40, 120);
    const bool low = rng.chance(0.6);
    const int count = low && rng.chance(0.4) ? 2 + rng.pick(4) : 1;
    const double rise = low ? rng.uniform(1, count > 1 ? 30 : 33) : rng.uniform(37, 70);
    const double run = rng.uniform(30, 80);
    b.floor(-kReach, xs);
    for (int i = 0; i < count; ++i) {
        const double x0 = xs + i * run, x1 = i + 1 == count ? xs + kReach : x0 + run;
        b.box({x0, -kReach, -20}, {xs + kReach, kReach, (i + 1) * rise}, i == 0 ? "step" : "stair");
        b.ground(x0, x1, -kReach, kReach, {0, 0, 1}, {0, 0, (i + 1) * rise}, low);
    }
    const double gap = std::max(0.0, b.gap());
    double phi = rng.uniform(-60, 60) * kPi / 180, y = 0;
    // A third of the low steps run beside a wall that the pawn also pushes on.
    const bool beside = low && rng.chance(0.33);
    if (beside) {
        const double wall_gap = std::max(0.0, b.gap());
        phi = rng.uniform(5, 70) * kPi / 180;
        y = 200 - b.support({0, 1, 0}) - wall_gap;
        b.wall({0, -1, 0}, {0, 200, 0}, "side wall", -20, 400);
    }
    b.start({xs - b.support({1, 0, 0}) - gap, y, kHalfHeight});
    b.scene.place = false;
    b.scene.ticks = 60;
    b.accel({std::cos(phi), std::sin(phi), 0});
    if (low) b.segment({1, 0, 0}, std::cos(phi), xs + (count - 1) * run + 1500);
    else if (std::fabs(std::sin(phi)) >= 0.05)
        b.segment({0, std::sin(phi) > 0 ? 1.0 : -1.0, 0}, std::fabs(std::sin(phi)));
    b.scene.desc = text("%d x rise %.3f run %.2f gap %.4f incidence %.2f deg%s", count, rise, run, gap,
                        phi * 180 / kPi, beside ? " beside a wall" : "");
    return b.scene;
}

// A ledge over a lower floor. The pawn walks off it, or starts falling flush
// beside it, and must come to rest on real ground.
Scene ledge(Rng& rng) {
    Builder b(rng, "ledge");
    const double drop = rng.chance(0.4) ? rng.uniform(3, 30) : rng.uniform(40, 300);
    b.box({-kReach, -kReach, -drop}, {0, kReach, 0}, "ledge");
    b.ground(-kReach, 0, -kReach, kReach, {0, 0, 1}, {0, 0, 0});
    b.quad({-kReach, -kReach, -drop}, {kReach, -kReach, -drop}, {kReach, kReach, -drop},
           {-kReach, kReach, -drop}, {0, 0, 1});
    b.half_space({0, 0, 1}, {0, 0, -drop}, "lower floor");
    b.ground(0, kReach, -kReach, kReach, {0, 0, 1}, {0, 0, -drop});
    b.scene.place = false;
    b.scene.must_land = true;
    b.scene.ticks = 55;
    if (rng.chance(0.4)) {
        // Falling beside the cliff. Up to two grid steps of overlap is contact,
        // so the box falls. A clear overlap lands on the ledge.
        const double overlap = rng.chance(0.6) ? (rng.pick(5) - 2) * kGrid : rng.uniform(0.5, 20);
        b.start({b.support({1, 0, 0}) - overlap, 0, kHalfHeight + rng.uniform(0, 20)});
        b.scene.physics = PHYS_Falling;
        b.scene.velocity = {0, 0, -200};
        b.scene.accel = 0;
        b.scene.z_grid = b.scene.z_ulp = 0;
        b.scene.desc = text("drop %.2f falling, overlap %.4f", drop, overlap);
    } else {
        const double phi = rng.uniform(-60, 60) * kPi / 180;
        b.start({-rng.uniform(10, 80), 0, kHalfHeight});
        b.accel({std::cos(phi), std::sin(phi), 0});
        b.scene.desc = text("drop %.2f walking off at %.2f deg", drop, phi * 180 / kPi);
    }
    return b.scene;
}

// An open ramp walked with small accelerations: nothing may stop the pawn.
Scene open_ramp(Rng& rng) {
    Builder b(rng, "open_ramp");
    const double slope = b.slope();
    b.ramp(slope);
    const double phi = rng.uniform(-180, 180) * kPi / 180;
    b.start({0, 0, kHalfHeight}, 40);
    b.scene.accel = rng.chance(0.3) ? 2048 : rng.uniform(150, 500);
    b.scene.ticks = 30;
    b.accel({std::cos(phi), std::sin(phi), 0});
    b.segment({std::cos(phi), std::sin(phi), 0}, 1 / (1 + slope * slope));
    b.scene.desc = text("slope %.3f deg heading %.2f deg accel %.0f", std::atan(slope) * 180 / kPi,
                        phi * 180 / kPi, b.scene.accel);
    return b.scene;
}

// Two walkable slopes meeting in a valley, walked along the crease.
Scene valley(Rng& rng) {
    Builder b(rng, "valley");
    const double s1 = std::tan(rng.uniform(5, 40) * kPi / 180), s2 = std::tan(rng.uniform(5, 40) * kPi / 180);
    const double r = kReach;
    b.quad({-r, 0, 0}, {r, 0, 0}, {r, r, r * s1}, {-r, r, r * s1}, {0, -s1, 1});
    b.quad({-r, -r, r * s2}, {r, -r, r * s2}, {r, 0, 0}, {-r, 0, 0}, {0, s2, 1});
    b.half_space({0, -s1, 1}, {0, 0, 0}, "left slope");
    b.half_space({0, s2, 1}, {0, 0, 0}, "right slope");
    b.ground(-r, r, 0, r, {0, -s1, 1}, {0, 0, 0});
    b.ground(-r, r, -r, 0, {0, s2, 1}, {0, 0, 0});
    const double phi = rng.uniform(-50, 50) * kPi / 180;
    b.start({-300, rng.uniform(-10, 10), kHalfHeight + 60}, 40);
    b.scene.ticks = 60;
    b.accel({std::cos(phi), std::sin(phi), 0});
    const double steep = std::max(s1, s2);
    b.segment({1, 0, 0}, std::cos(phi) / (1 + steep * steep));
    b.scene.desc = text("slopes %.2f and %.2f deg heading %.2f deg", std::atan(s1) * 180 / kPi,
                        std::atan(s2) * 180 / kPi, phi * 180 / kPi);
    return b.scene;
}

struct Kind {
    const char* name;
    Scene (*make)(Rng&);
};
const Kind kKinds[] = {
    {"floor_wall", floor_wall}, {"thin_graze", thin_graze}, {"ramp_wall", ramp_wall},
    {"corridor", corridor},     {"corner", corner},         {"wall_end", wall_end},
    {"sloped_quad", sloped_quad}, {"step", step},           {"ledge", ledge},
    {"open_ramp", open_ramp},   {"valley", valley}, {"deep_graze", deep_graze},
};

// --- running a scene -------------------------------------------------------
struct TickState {
    D3 p;                    // local position
    Vec3 location, velocity; // raw floats
    uint8_t physics = 0;
    bool on_floor = false;
};
using Run = std::vector<TickState>;

Vec3 world_point(D3 local, D3 origin) {
    return {float(local.x + origin.x), float(local.y + origin.y), float(local.z + origin.z)};
}

bool same_bits(const Vec3& a, const Vec3& b) { return std::memcmp(&a, &b, sizeof a) == 0; }

struct Harness {
    Fixture f;
    Object* pawn = nullptr;
    std::string path;
    bool trace = false;

    Harness() {
        pawn = f.ok ? f.level_pawn_obj() : nullptr;
        // The live pawn integrator, as pad input selects it.
        set_pawn_native_braking(pawn, true);
        char name[] = "/tmp/amr-movement-fuzz-XXXXXX";
        const int fd = mkstemp(name);
        if (fd >= 0) close(fd);
        path = name;
    }
    ~Harness() { std::remove(path.c_str()); }

    // Ticks the translated scene in one cooked format.
    bool run(const Scene& scene, D3 origin, unsigned format, Run* out, D3 storage_origin = {}) {
        CollisionGeometry geometry;
        for (const Tri& t : scene.tris)
            geometry.add_triangle(world_point(t.v[0], origin), world_point(t.v[1], origin),
                                  world_point(t.v[2], origin));
        geometry.finalize();
        const std::vector<uint8_t> key{1, 2, 3, 4, 5, 6, 7, 8};
        std::string error;
        const bool saved = format == 1 ? geometry.save_level_cooked(path, f.lk, key, {}, &error)
                                       : geometry.save_level_instanced(path, f.lk, key, {}, &error);
        auto loaded = std::make_unique<CollisionGeometry>();
        if (!saved || !loaded->load_level_cooked(path, f.lk, key, {}, &error, format)) return false;
        LevelCollisionWorld cw;
        if (!cw.adopt("fuzz", std::move(loaded))) return false;
        set_collision_world(&cw);
        reset_pawn(pawn, world_point(scene.start, origin), PHYS_Walking);
        bool ok = true;
        if (scene.place) ok = place_pawn_on_floor(*f.world, pawn);
        Vec3 loc = vec_prop(pawn, "Location");
        loc.z = float(double(loc.z) + scene.z_grid * kGrid);
        for (int i = 0; i < std::abs(scene.z_ulp); ++i)
            loc.z = std::nextafter(loc.z, scene.z_ulp > 0 ? INFINITY : -INFINITY);
        put_vec_prop(pawn, "Location", loc);
        put_byte_prop(pawn, "Physics", scene.physics);
        put_vec_prop(pawn, "Velocity",
                     Vec3{float(scene.velocity.x), float(scene.velocity.y), float(scene.velocity.z)});
        const D3 a = scene.accel_dir * scene.accel;
        out->clear();
        for (int tick = 0; tick <= scene.ticks && ok; ++tick) {
            if (tick) {
                put_vec_prop(pawn, "Acceleration", Vec3{float(a.x), float(a.y), float(a.z)});
                tick_pawn(*f.world, pawn, float(scene.dt));
            }
            if (storage_origin.x || storage_origin.y || storage_origin.z) {
                // In the origin replay, store the tick's result with the same
                // float spacing as the translated pawn's Location property.
                const Vec3 local = vec_prop(pawn, "Location");
                const Vec3 stored = world_point({local.x, local.y, local.z}, storage_origin);
                put_vec_prop(pawn, "Location",
                             {float(stored.x - storage_origin.x), float(stored.y - storage_origin.y),
                              float(stored.z - storage_origin.z)});
            }
            TickState s;
            s.location = vec_prop(pawn, "Location");
            s.velocity = vec_prop(pawn, "Velocity");
            s.p = {double(s.location.x) - origin.x, double(s.location.y) - origin.y,
                   double(s.location.z) - origin.z};
            s.physics = byte_prop(pawn, "Physics");
            s.on_floor = tick ? pawn_movement_info(pawn).on_floor : scene.physics == PHYS_Walking;
            out->push_back(s);
            if (trace)
                std::printf("  tick %3d p (%.4f, %.4f, %.4f) v (%.3f, %.3f, %.3f) phys %u floor %d walls %d\n",
                            tick, s.p.x, s.p.y, s.p.z, double(s.velocity.x), double(s.velocity.y),
                            double(s.velocity.z), s.physics, int(s.on_floor),
                            tick ? pawn_movement_info(pawn).wall_hits : 0);
        }
        set_collision_world(nullptr);
        return ok;
    }
};

// --- invariants ------------------------------------------------------------
// Signed distance between the box and a half-space solid: negative when the
// box is inside it.
double clearance(const Solid& s, D3 p) { return ddot(s.normal, p) - s.offset - box_support(s.normal); }

double penetration(const Solid& s, D3 p) {
    if (s.verts.empty()) return -clearance(s, p);
    double depth = 1e30;
    auto axis = [&](D3 l) {
        const double n = dlen(l);
        if (n < 1e-9) return;
        l = l * (1 / n);
        double lo = 1e30, hi = -1e30;
        for (const D3& v : s.verts) {
            lo = std::min(lo, ddot(v, l));
            hi = std::max(hi, ddot(v, l));
        }
        const double c = ddot(p, l), r = box_support(l);
        depth = std::min(depth, std::min(hi - (c - r), (c + r) - lo));
    };
    for (const D3& l : s.axes) axis(l);
    return depth;
}

// Highest ground under the box footprint grown by `grow`. Returns false when
// no patch reaches under it.
bool ground_under(const Scene& scene, D3 p, double grow, double* height, bool* reachable) {
    bool found = false;
    const double w = kHalfWidth + grow;
    for (const Patch& patch : scene.ground) {
        std::vector<D3> poly = patch.poly;
        // Clip the patch to the footprint, one edge of the square at a time.
        for (int edge = 0; edge < 4 && !poly.empty(); ++edge) {
            const double sign = edge & 1 ? -1 : 1;
            const bool along_x = edge < 2;
            const double limit = (along_x ? p.x : p.y) * sign + w;
            auto side = [&](const D3& v) { return limit - (along_x ? v.x : v.y) * sign; };
            std::vector<D3> next;
            for (size_t i = 0; i < poly.size(); ++i) {
                const D3 &a = poly[i], &b = poly[(i + 1) % poly.size()];
                const double da = side(a), db = side(b);
                if (da >= 0) next.push_back(a);
                if ((da >= 0) != (db >= 0)) next.push_back(a + (b - a) * (da / (da - db)));
            }
            poly.swap(next);
        }
        for (const D3& v : poly) {
            const double h = patch.height(v.x, v.y);
            if (!found || h > *height) {
                *height = h;
                *reachable = patch.reachable;
            }
            found = true;
        }
    }
    return found;
}

enum Invariant { kTunnel, kPin, kHeight, kMonotone, kTranslation, kFormats, kInvariants };
const char* const kInvariantNames[] = {
    "no tunnelling through a closed surface", "no pin while a direction is free",
    "no height gained beyond step-up",        "monotone progress along a free slide",
    "translated copies agree",                "ALC1 and ALC3 agree",
};

struct Tally {
    long checks[kInvariants] = {};
    long failures[kInvariants] = {};
    int printed = 0;
    int print_limit = 40;
    void fail(Invariant i, const Scene& scene, int index, const std::string& what) {
        ++failures[i];
        if (printed++ < print_limit)
            std::printf("    %s: %s:%d (%s) %s\n", kInvariantNames[i], scene.kind.c_str(), index,
                        scene.desc.c_str(), what.c_str());
    }
};

// Checks one run against the invariants that need only its own ticks.
void check_run(const Scene& scene, int index, const Run& run, const char* where, Tally* tally) {
    bool tunnel = false, pin = false, height = false, monotone = false;
    std::string tunnel_text, pin_text, height_text, monotone_text;
    std::vector<int> slow(scene.segments.size(), 0);
    for (size_t tick = 0; tick < run.size(); ++tick) {
        const TickState& now = run[tick];
        for (const Solid& s : scene.solids) {
            const double depth = penetration(s, now.p);
            const double limit = s.starts_inside ? penetration(s, run.front().p) + kGrid
                                                 : kPenetrationTol;
            if (depth > limit && !tunnel) {
                tunnel = true;
                tunnel_text = text("%s tick %zu: %.4f uu inside %s", where, tick, depth, s.name);
            }
        }
        if (now.physics == PHYS_Walking && now.on_floor && !height) {
            double under = 0, over = 0;
            bool reach_under = true, reach_over = true;
            const bool any = ground_under(scene, now.p, kRestTol, &over, &reach_over);
            const bool inner = ground_under(scene, now.p, -kRestTol, &under, &reach_under);
            const double bottom = now.p.z - kHalfHeight;
            if (!any || bottom > over + kRestTol || (inner && bottom < under - kRestTol)) {
                height = true;
                height_text = text("%s tick %zu: walking with its base at %.4f, ground %.4f", where, tick,
                                   bottom, any ? over : -1e9);
            } else if (inner && !reach_under && bottom > under - kRestTol) {
                height = true;
                height_text = text("%s tick %zu: resting on ground out of reach at %.4f", where, tick, under);
            }
        }
        if (!tick) continue;
        const TickState& before = run[tick - 1];
        const double rise = now.p.z - before.p.z;
        if (!height && (rise > kStepHeight + 0.5 + kRestTol ||
                        (before.physics == PHYS_Falling && now.physics == PHYS_Falling && rise > kRestTol))) {
            height = true;
            height_text = text("%s tick %zu: rose %.4f uu in one tick", where, tick, rise);
        }
        if (before.physics != PHYS_Walking || now.physics != PHYS_Walking) continue;
        for (size_t i = 0; i < scene.segments.size(); ++i) {
            const Segment& seg = scene.segments[i];
            if (ddot(before.p, seg.dir) >= seg.to) continue;
            if (seg.clear_of >= 0 && clearance(scene.solids[size_t(seg.clear_of)], before.p) < 8) continue;
            if (seg.touching >= 0 && clearance(scene.solids[size_t(seg.touching)], before.p) > 0.5) {
                slow[i] = 0;
                continue;
            }
            const double gained = ddot(now.p - before.p, seg.dir);
            if (gained < -kBackwardTol && !monotone) {
                monotone = true;
                monotone_text = text("%s tick %zu: moved %.4f uu backwards", where, tick, gained);
            }
            slow[i] = gained < seg.bound ? slow[i] + 1 : 0;
            if (slow[i] >= 3 && !pin) {
                pin = true;
                pin_text = text("%s tick %zu: %.5f uu per tick, at least %.5f expected", where, tick, gained,
                                seg.bound);
            }
        }
    }
    if (scene.must_land && !run.empty() && !pin &&
        !(run.back().physics == PHYS_Walking && run.back().on_floor)) {
        pin = true;
        pin_text = text("%s: still falling after %d ticks", where, scene.ticks);
    }
    ++tally->checks[kTunnel];
    ++tally->checks[kPin];
    ++tally->checks[kHeight];
    ++tally->checks[kMonotone];
    if (tunnel) tally->fail(kTunnel, scene, index, tunnel_text);
    if (pin) tally->fail(kPin, scene, index, pin_text);
    if (height) tally->fail(kHeight, scene, index, height_text);
    if (monotone) tally->fail(kMonotone, scene, index, monotone_text);
}

double worst_gap(const Run& a, const Run& b, size_t* at = nullptr) {
    double worst = 0;
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) {
        const double d = dlen(a[i].p - b[i].p);
        if (d > worst) {
            worst = d;
            if (at) *at = i;
        }
    }
    return worst;
}

// A rounded start can put an edge contact on the preceding or following
// tick. Accept only if one nearby start reproduces the entire translated
// displacement history within the ordinary output tolerance.
bool matches_nearby_start(Harness& h, Scene scene, D3 origin, const Run& translated,
                          double allowed) {
    const D3 start = scene.start;
    for (int x : {0, -1, 1}) {
        for (int y : {0, -1, 1}) {
            const D3 offset{x * kGrid, y * kGrid, 0};
            scene.start = start + offset;
            Run nearby;
            if (!h.run(scene, {}, 1, &nearby, origin) || nearby.size() != translated.size())
                return false;
            for (auto& sample : nearby) sample.p = sample.p - offset;
            const double gap = worst_gap(nearby, translated);
            if (gap <= allowed) {
                std::printf("      reference offset (%+.5f, %+.5f) uu, max gap %.4f uu\n",
                            offset.x, offset.y, gap);
                return true;
            }
        }
    }
    return false;
}

D3 grid_origin(Rng& rng, int which) {
    switch (which) {
    case 0: return {0, 0, 0};
    case 1: return {34138, 2406, 116704};
    case 2: return {-143937, -70605, -134665};
    default:
        return {quantize(rng.uniform(-150000, 150000)), quantize(rng.uniform(-150000, 150000)),
                quantize(rng.uniform(-150000, 150000))};
    }
}

}  // namespace

TEST(movement_fuzz_invariants_in_alc1_and_alc3) {
    Harness h;
    CHECK(h.pawn != nullptr);
    if (!h.pawn) return;
    const char* env = std::getenv("AMR_FUZZ_SCENES");
    const int scenes = env ? std::atoi(env) : 150;
    env = std::getenv("AMR_FUZZ_SEED");
    const uint64_t seed = env ? std::strtoull(env, nullptr, 10) : 20261201ull;
    const char* only = std::getenv("AMR_FUZZ_ONLY");
    Tally tally;
    env = std::getenv("AMR_FUZZ_PRINT");
    if (env) tally.print_limit = std::atoi(env);
    long runs = 0, strict_differences = 0;
    for (size_t k = 0; k < sizeof kKinds / sizeof kKinds[0]; ++k) {
        const Kind& kind = kKinds[k];
        Tally before = tally;
        for (int index = 0; index < scenes; ++index) {
            if (only && text("%s:%d", kind.name, index) != only) continue;
            Rng rng{seed * 1000003ull + k * 7919ull + uint64_t(index) * 104729ull};
            Scene scene = kind.make(rng);
            // Tick counts are written for 30 Hz. Keep the simulated time.
            scene.ticks = int(std::lround(scene.ticks / 30.0 / scene.dt));
            h.trace = only != nullptr;
            if (h.trace) std::printf("%s:%d %s\n", kind.name, index, scene.desc.c_str());
            Run base;
            for (int o = 0; o < 4; ++o) {
                const D3 origin = grid_origin(rng, o);
                Run alc1, alc3;
                if (h.trace) std::printf(" origin (%.3f, %.3f, %.3f) ALC1\n", origin.x, origin.y, origin.z);
                const bool ok1 = h.run(scene, origin, 1, &alc1);
                const bool keep = h.trace;
                h.trace = false;
                const bool ok3 = h.run(scene, origin, 3, &alc3);
                h.trace = keep;
                runs += 2;
                CHECK(ok1 && ok3);
                if (!ok1 || !ok3) continue;
                ++tally.checks[kFormats];
                bool same = alc1.size() == alc3.size();
                for (size_t i = 0; same && i < alc1.size(); ++i)
                    same = same_bits(alc1[i].location, alc3[i].location) &&
                           same_bits(alc1[i].velocity, alc3[i].velocity) &&
                           alc1[i].physics == alc3[i].physics && alc1[i].on_floor == alc3[i].on_floor;
                if (!same) tally.fail(kFormats, scene, index, text("origin %d", o));
                check_run(scene, index, alc1, text("origin %d", o).c_str(), &tally);
                if (o == 0) {
                    base = alc1;
                    continue;
                }
                ++tally.checks[kTranslation];
                size_t at = 0;
                const double apart = worst_gap(base, alc1, &at);
                const double allowed = kTranslationTol + kTranslationPerTick * scene.ticks;
                if (apart <= allowed) continue;
                ++strict_differences;
                std::printf("    strict translation: %s:%d origin %d tick %zu gap %.4f uu\n",
                            kind.name, index, o, at, apart);

                if (!matches_nearby_start(h, scene, origin, alc1, allowed))
                    tally.fail(kTranslation, scene, index, text("origin %d exceeds %.4f uu", o, allowed));
            }
        }
        std::printf("  %-12s", kind.name);
        for (int i = 0; i < kInvariants; ++i)
            std::printf(" %ld/%ld", tally.failures[i] - before.failures[i], tally.checks[i] - before.checks[i]);
        std::printf("\n");
    }
    std::printf("  movement fuzz: seed %" PRIu64 ", %d scenes per kind, %ld runs\n", seed, scenes, runs);
    std::printf("  strict translation diagnostic: %ld differences in %ld checks\n",
                strict_differences, tally.checks[kTranslation]);
    const char* strict = std::getenv("AMR_FUZZ_STRICT_TRANSLATION");
    if (strict && std::strcmp(strict, "1") == 0) CHECK_EQ(strict_differences, 0l);
    for (int i = 0; i < kInvariants; ++i) {
        std::printf("  %-40s %ld violations in %ld checks\n", kInvariantNames[i], tally.failures[i],
                    tally.checks[i]);
        CHECK_EQ(tally.failures[i], 0l);
    }
}
